#include "stm32f030x8.h"
#include "io.h"
#include "mastertronic_pi_light.h"

extern uint32_t _stack, _bss, _ebss, _data, _edata, _load;
void reset(void);
static void fatal(void);
static void tick(void);
static void step_irq(void);
typedef void (*Vector)(void);
__attribute__((section(".vectors"),used))
const Vector vectors[48] = {
  [0]=(Vector)&_stack, [1]=reset, [2 ... 14]=fatal, [15]=tick,
  [16 ... 31]=fatal, [16+TIM3_IRQn]=step_irq, [33 ... 47]=fatal
};

static volatile uint32_t ms, emitted, target, reload;
static volatile uint8_t high;
static uint8_t adc_ok, opt_addr, opt_id;
static uint32_t opt_since;
static void tick(void) { ++ms; }
static void pin(GPIO_TypeDef *port, unsigned n, unsigned value) {
  port->BSRR = MT_BIT(n + (value ? 0u : 16u));
}
static void mode(GPIO_TypeDef *p, unsigned n, unsigned m, unsigned af) {
  unsigned shift=(n&7)*4;
  p->AFR[n>>3]=(p->AFR[n>>3]&~(15u<<shift))|(af<<shift);
  p->MODER=(p->MODER&~(3u<<(2*n)))|(m<<(2*n));
}
typedef struct { GPIO_TypeDef *port; uint8_t bit; } Pin;
static const Pin drives[MT_COUNT][2]={
 [MT_A]={{GPIOD,2},{GPIOB,3}}, [MT_B]={{GPIOC,12},{GPIOC,11}},
 [MT_C]={{GPIOB,5},{GPIOB,4}}, [MT_X]={{GPIOB,12},{GPIOB,15}},
 [MT_Y]={{GPIOA,15},{GPIOC,10}}, [MT_TRAY]={{GPIOB,8},{GPIOB,9}},
 [MT_SYR]={{GPIOC,9},{GPIOA,8}}
};
static void safe_gpio(void) {
  RCC->AHBENR |= RCC_AHBENR_GPIOAEN|RCC_AHBENR_GPIOBEN|RCC_AHBENR_GPIOCEN|
                 RCC_AHBENR_GPIODEN|RCC_AHBENR_GPIOFEN;
  (void)RCC->AHBENR;
  // Establish levels first, especially PB1 (active low driver enable).
  GPIOB->BSRR=MT_BIT(1)|((MT_BIT(0)|MT_BIT(2)|MT_BIT(10))<<16);
  GPIOF->BSRR=(MT_BIT(6)|MT_BIT(7))<<16;
  mode(GPIOB,1,1,0); mode(GPIOB,0,1,0); mode(GPIOB,2,1,0);
  mode(GPIOB,10,1,0); mode(GPIOF,6,1,0); mode(GPIOF,7,1,0);
  for(unsigned i=0;i<MT_COUNT;i++) for(unsigned j=0;j<2;j++) {
    const Pin *p=&drives[i][j];
    if(p->port) { pin(p->port,p->bit,0); mode(p->port,p->bit,1,0); }
  }
  mode(GPIOA,0,3,0);
  mode(GPIOA,1,0,0); mode(GPIOB,13,0,0); mode(GPIOB,14,0,0);
  mode(GPIOA,4,0,0); mode(GPIOF,5,0,0);
  mode(GPIOA,7,0,0); mode(GPIOA,12,0,0);
  // Disconnected timer output, as in the original PWM stop path.
  mode(GPIOA,11,0,0);
}
static void fatal(void) {
  __disable_irq();
  safe_gpio();
  NVIC_SystemReset();
  for (;;) {}
}

static void clocks(void) {
  FLASH->ACR=FLASH_ACR_LATENCY|FLASH_ACR_PRFTBE;
  RCC->CFGR=RCC_CFGR_PLLSRC_HSI_DIV2 | RCC_CFGR_PLLMUL12;
  RCC->CR|=RCC_CR_PLLON;
  while (!(RCC->CR & RCC_CR_PLLRDY)) {}
  RCC->CFGR|=RCC_CFGR_SW_PLL;
  while ((RCC->CFGR & RCC_CFGR_SWS)!=RCC_CFGR_SWS_PLL) {}
  RCC->APB1ENR|=RCC_APB1ENR_TIM3EN|RCC_APB1ENR_I2C1EN;
  RCC->APB2ENR|=RCC_APB2ENR_USART1EN|RCC_APB2ENR_TIM1EN|RCC_APB2ENR_ADCEN;
  (void)RCC->APB2ENR;
  SysTick->LOAD=48000-1;
  SysTick->VAL=0;
  SysTick->CTRL=7;
  NVIC_EnableIRQ(TIM3_IRQn);
  mode(GPIOA,9,2,1); mode(GPIOA,10,2,1);
  GPIOA->PUPDR |= 1u<<20;
  USART1->BRR=417;
  USART1->CR1=USART_CR1_TE|USART_CR1_RE|USART_CR1_UE;
}

static void watchdog(void) {
  IWDG->KR=0xcccc;
  IWDG->KR=0x5555;
  IWDG->PR=3;  // /32, about 0.4 seconds at nominal 40 kHz
  IWDG->RLR=499;
  while (IWDG->SR) {}
  IWDG->KR=0xaaaa;
}

uint32_t hw_inputs(void) {
  uint32_t a=GPIOA->IDR,b=GPIOB->IDR,f=GPIOF->IDR;
  return ((a>>1)&1u)|((b>>13)&2u)|((b>>11)&4u)|((f>>2)&8u)|(a&16u);
}
// Encoder feedback read by FW01.04.14 at offsets 414E (X) and 4290 (Y).
uint32_t hw_encoder(unsigned ch) {
  return (GPIOA->IDR >> (ch==MT_X ? 12 : 7))&1u;
}
static void init_adc(void) {
  ADC1->CFGR2=ADC_CFGR2_CKMODE_1; // 48 MHz / 4
  ADC1->CR=ADC_CR_ADCAL;
  uint32_t t=ms;
  while (ADC1->CR & ADC_CR_ADCAL) if(ms-t>=5) return;
  for(volatile unsigned i=0;i<40;i++) {}
  ADC1->SMPR=ADC_SMPR_SMP;
  ADC1->CHSELR=1;
  ADC1->CFGR1=0; // Single conversion on demand, one PA0 channel.
  ADC1->CR=ADC_CR_ADEN;
  while (!(ADC1->ISR & ADC_ISR_ADRDY)) if(ms-t>=10) return;
  adc_ok=1;
}
uint16_t hw_adc(void) {
  if (!adc_ok || (ADC1->CR & ADC_CR_ADSTART)) return 0xffff;
  // Discard any late completion from a previous timeout. At 12 MHz
  // the longest sample plus conversion takes about 21 us.
  ADC1->ISR=ADC_ISR_EOC|ADC_ISR_EOS|ADC_ISR_OVR;
  ADC1->CR|=ADC_CR_ADSTART;
  for (unsigned i=0;i<512;++i)
    if (ADC1->ISR & ADC_ISR_EOC) return (uint16_t)ADC1->DR;
  return 0xffff;
}
uint32_t hw_emitted(void) { return emitted; }

static void step_off(void) {
  TIM3->CR1=0;
  TIM3->DIER=0;
  TIM3->SR=0;
  NVIC_ClearPendingIRQ(TIM3_IRQn);
  pin(GPIOB,1,1);
  pin(GPIOB,0,0);
  high=0;
}
static void step_irq(void) {
  if (!(TIM3->SR & TIM_SR_UIF)) return;
  TIM3->SR=0;
  TIM3->ARR=reload;
  high^=1;
  pin(GPIOB,0,high);
  if (!high && ++emitted>=target) step_off();
}
static uint32_t half_period(uint32_t hz) {
  // 24 MHz timer. Avoid requiring a compiler runtime on Cortex-M0.
  uint32_t dividend=12000000u+hz/2, result=0;
  for (int i=15;i>=0;i--)
    if ((hz<<i)<=dividend) { dividend-=hz<<i; result|=1u<<i; }
  return result-1;
}
void hw_off(unsigned ch) {
  if (ch==MT_STEP) { step_off(); return; }
  if (ch==MT_MIX) {
    TIM1->CCER=0; TIM1->BDTR=0; TIM1->CR1=0;
    mode(GPIOA,11,0,0);
  } else if (ch==MT_LED) {
    pin(GPIOF,6,0); pin(GPIOF,7,0); pin(GPIOB,10,0);
  } else {
    for (unsigned j=0;j<2;j++) pin(drives[ch][j].port, drives[ch][j].bit,0);
  }
}
static void brake(unsigned ch) {
  // Both bridge inputs high, including the stock syringe stop at 0x6A56.
  for (unsigned j=0;j<2;j++) pin(drives[ch][j].port, drives[ch][j].bit,1);
}
void hw_drive(unsigned ch,uint32_t value,uint32_t count,uint32_t hz) {
  // Resume from the syringe brake by lowering the opposite input first.
  // Going through both low on every pulse could briefly command reverse.
  if (ch==MT_SYR) {
    const Pin *other=&drives[ch][value==1 ? 1 : 0];
    const Pin *drive=&drives[ch][value==1 ? 0 : 1];
    pin(other->port,other->bit,0);
    pin(drive->port,drive->bit,1);
    return;
  }
  hw_off(ch);
  if (ch==MT_STEP) {
    pin(GPIOB,2,value==2);
    // Time-only commands stop in mt_tick. The timer never runs without a deadline.
    emitted=0; target=count ? count : UINT32_MAX; reload=half_period(hz);
    TIM3->PSC=1;
    TIM3->ARR=47999; // 2 ms setup before the first rising edge
    TIM3->EGR=TIM_EGR_UG;
    TIM3->SR=0;
    pin(GPIOB,1,0);
    TIM3->DIER=TIM_DIER_UIE;
    TIM3->CR1=TIM_CR1_CEN;
  } else if (ch==MT_MIX) {
    TIM1->PSC=0; TIM1->ARR=2000;
    TIM1->CCR4=2000u-20u*value;
    TIM1->CCMR2=TIM_CCMR2_OC4M_1|TIM_CCMR2_OC4M_2;
    TIM1->EGR=TIM_EGR_UG;
    TIM1->CCER=TIM_CCER_CC4E;
    TIM1->BDTR=TIM_BDTR_MOE;
    TIM1->CR1=TIM_CR1_CEN;
    mode(GPIOA,11,2,2);
  } else if (ch==MT_LED) {
    if (value==3) pin(GPIOB,10,1);
    else pin(GPIOF,value+5,1);
  } else {
    const Pin *p=&drives[ch][value-1];
    pin(p->port,p->bit,1);
  }
}

// PB6/PB7, HSI kernel clock. Failed transfers never reuse an old result.
static void i2c_init(void) {
  GPIOB->OTYPER|=0xc0;
  GPIOB->PUPDR=(GPIOB->PUPDR&~0xf000u)|0x5000u;
  mode(GPIOB,6,2,1); mode(GPIOB,7,2,1);
  RCC->CFGR3 &= ~RCC_CFGR3_I2C1SW;
  I2C1->CR1=0;
  I2C1->TIMINGR=0x2000090e;
  I2C1->CR1=I2C_CR1_PE;
}
static int i2c_wait(uint32_t mask) {
  uint32_t t=ms;
  for (;;) {
    uint32_t flags=I2C1->ISR;
    if ((flags & (I2C_ISR_NACKF|I2C_ISR_BERR|I2C_ISR_ARLO|I2C_ISR_OVR)) || ms-t>=3) {
      i2c_init();
      return 0;
    }
    if (flags&mask) return 1;
  }
}
static int reg_io(unsigned addr,unsigned reg,int write,uint8_t *buf,unsigned n) {
  I2C1->ICR=0x3f38;
  uint32_t base=addr<<1;
  I2C1->CR2=base|I2C_CR2_START|(write ? (2u<<16)|I2C_CR2_AUTOEND : (1u<<16));
  if (!i2c_wait(I2C_ISR_TXIS)) return 0;
  I2C1->TXDR=reg;
  if (write) {
    if (!i2c_wait(I2C_ISR_TXIS)) return 0;
    I2C1->TXDR=buf[0];
  } else {
    if (!i2c_wait(I2C_ISR_TC)) return 0;
    I2C1->CR2=base|I2C_CR2_START|I2C_CR2_RD_WRN|I2C_CR2_AUTOEND|(n<<16);
    for (unsigned i=0;i<n;i++) {
      if (!i2c_wait(I2C_ISR_RXNE)) return 0;
      buf[i]=(uint8_t)I2C1->RXDR;
    }
  }
  if (!i2c_wait(I2C_ISR_STOPF)) return 0;
  I2C1->ICR=I2C_ICR_STOPCF;
  return 1;
}
static int optical_enable(unsigned addr) {
  uint8_t on=3, gain=16;
  return reg_io(addr,0xa1,1,&gain,1) && reg_io(addr,0xa0,1,&on,1);
}
static void optical_init(void) {
  i2c_init();
  for (unsigned addr=0x29;addr<=0x39;addr+=16) {
    if (!reg_io(addr,0xb2,0,&opt_id,1)) continue;
    if ((addr==0x29 && opt_id!=0x50) ||
        (addr==0x39 && opt_id!=0x34 && opt_id!=0x3d)) continue;
    if (optical_enable(addr)) {
      opt_addr=(uint8_t)addr;
      opt_since=ms;
      return;
    }
  }
}
int hw_light(uint32_t *out) {
  uint8_t d[2];
  if (!opt_addr) optical_init();
  if (!opt_addr || ms-opt_since<500 || !reg_io(opt_addr,0xb4,0,d,2)) return 0;
  *out=(uint32_t)d[0]|((uint32_t)d[1]<<8)|((uint32_t)opt_id<<16)|((uint32_t)opt_addr<<24);
  return 1;
}

// TSL2591: one LIGHT_READ, one optional restart of the ALS and one fresh
// integration. Do not retry the dark reference (zero is expected there).
// Report what we found *before* reconfiguration, while it is still visible.
static struct {
  uint32_t since, next;
  uint8_t pending, report, reason;
} light_retry;

static unsigned optical_diagnosis(void) {
  uint8_t enable, control, status;
  if (!reg_io(opt_addr,0xa0,0,&enable,1) || !reg_io(opt_addr,0xa1,0,&control,1) ||
      !reg_io(opt_addr,0xb3,0,&status,1)) return MT_LIGHT_BUS;
  if (!enable && !control) return MT_LIGHT_DEFAULTS;
  if ((enable&3)!=3) return MT_LIGHT_DISABLED;
  if (control!=0x10 || enable!=3) return MT_LIGHT_SETTINGS;
  return (status&1) ? MT_LIGHT_ZERO : MT_LIGHT_NOT_READY;
}

static void finish_light(MtFrame *r, unsigned reason) {
  mt_reply_status(r,ms);
  if (light_retry.report) r->a|=reason<<MT_LIGHT_DIAG_SHIFT;
  mt_pack(r);
  light_retry.pending=0;
}

static void begin_light_retry(const MtFrame *q,MtFrame *r) {
  if (r->result || !(r->a&MT_BIT(MT_LED)) || (r->d&65535u) ||
      opt_addr!=0x29 || opt_id!=0x50) return;
  light_retry.report=q->a==MT_LIGHT_DIAG_COOKIE;
  light_retry.reason=optical_diagnosis();
  i2c_init();
  uint8_t id, off=0;
  if (!reg_io(opt_addr,0xb2,0,&id,1) || id!=opt_id ||
      !reg_io(opt_addr,0xa0,1,&off,1) || !optical_enable(opt_addr)) {
    finish_light(r,MT_LIGHT_SETUP_FAILED);
    return;
  }
  light_retry.since=ms;
  light_retry.next=120;
  light_retry.pending=1;
}

static void poll_light_retry(MtFrame *r,uint32_t now) {
  // Keep the original LED deadline. The UART, leak and heartbeat checks
  // continue throughout the 100 ms integration. Leave margin under 300 ms.
  const uint32_t elapsed=now-light_retry.since;
  mt_reply_status(r,now);
  if (!(r->a&MT_BIT(MT_LED)) || elapsed>=200) {
    finish_light(r,MT_LIGHT_RETRY_FAILED);
    return;
  }
  if (elapsed<light_retry.next) return;
  uint8_t status;
  if (!reg_io(opt_addr,0xb3,0,&status,1)) {
    finish_light(r,MT_LIGHT_RETRY_FAILED);
    return;
  }
  if (!(status&1)) { light_retry.next=elapsed+10; return; }
  // hw_light only sets d after both bytes have arrived. On failure keep
  // the original zero with its ID and address, never an old measurement.
  const int ok=hw_light(&r->d);
  finish_light(r,ok ? light_retry.reason : MT_LIGHT_RETRY_FAILED);
}

static void delay_us(uint32_t us) {
  uint32_t start=SysTick->VAL, cycles=us*48u;
  while (cycles) {
    uint32_t cur=SysTick->VAL;
    uint32_t delta=(start>=cur ? start-cur : start+48000-cur);
    if (delta>=cycles) break;
    cycles-=delta; start=cur;
  }
}
static void lcd_byte(unsigned rs, uint8_t val) {
  pin(GPIOA,5,rs);
  GPIOC->BSRR=(uint32_t)val|((uint32_t)(val^255u)<<16);
  delay_us(2); pin(GPIOA,3,1); delay_us(2); pin(GPIOA,3,0); delay_us(60);
}
int hw_line(unsigned row,const uint8_t *text) {
  static int initialized;
  if (!initialized) {
    for (unsigned i=0;i<8;i++) { GPIOC->OTYPER|=MT_BIT(i); mode(GPIOC,i,1,0); }
    pin(GPIOA,3,0); pin(GPIOA,5,0); pin(GPIOA,6,0);
    mode(GPIOA,3,1,0); mode(GPIOA,5,1,0); mode(GPIOA,6,1,0);
    lcd_byte(0,0x38); delay_us(5000); lcd_byte(0,0x38); delay_us(200);
    lcd_byte(0,0x38); lcd_byte(0,6); lcd_byte(0,12); lcd_byte(0,1); delay_us(2000);
    initialized=1;
  }
  lcd_byte(0,row ? 0xc0 : 0x80);
  for (unsigned i=0;i<16;i++) lcd_byte(1,text[i]);
  return 1;
}

void reset(void) {
  uint32_t *src=&_load;
  for (uint32_t *p=&_data;p<&_edata;p++) *p=*src++;
  for (uint32_t *p=&_bss;p<&_ebss;p++) *p=0;
  safe_gpio();
  clocks();
  watchdog();
  init_adc();
  optical_init();
  mt_setup_position((const volatile int32_t *)0x0800fc00u,brake);
  static MtRx rx;
  static MtFrame reply;
  unsigned sent=sizeof(reply);
  int waiting=0;
  uint32_t last=ms, last_byte=ms;
  for (;;) {
    uint32_t now=ms;
    mt_position_poll(now);
    if (last!=now) {
      mt_tick(now); last=now; IWDG->KR=0xaaaa;
    }
    if (rx.n && now-last_byte>40) { rx.n=0; mt_corrupt(); }
    uint32_t status=USART1->ISR;
    if (status & 15u) {
      USART1->ICR=15u; (void)USART1->RDR; rx.n=0; mt_corrupt();
    } else if (status & USART_ISR_RXNE) {
      last_byte=now;
      int done=mt_byte(&rx,(uint8_t)USART1->RDR);
      if (done<0) mt_corrupt();
      if (done>0 && ((!waiting && sent==sizeof(reply)) || rx.value.op==MT_KILL ||
          ((waiting || light_retry.pending) && (rx.value.op==MT_STOP || rx.value.op==MT_DISARM)))) {
        light_retry.pending=0;
        waiting=!mt_request(&rx.value,&reply,now);
        if (rx.value.op==MT_LIGHT_READ) begin_light_retry(&rx.value,&reply);
        sent=0;
      }
    }
    if (waiting) {
      if (!mt_finish_syringe(&reply,now)) continue;
      waiting=0;
    }
    if (light_retry.pending) {
      if (ms!=now) continue;
      poll_light_retry(&reply,now);
    }
    if (!light_retry.pending && sent<sizeof(reply) && (status&USART_ISR_TXE))
      USART1->TDR=((const uint8_t *)&reply)[sent++];
  }
}
