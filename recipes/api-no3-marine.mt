# V01.05.77 program 100, NI_API_M_00.00.20
recipe API NO3 Marine
# Startup: API Nitrate Marine. Check the large stir bar in reagent 2 and needle clearance 100 pulses above normal vial depth.
slot no3_api_1
slot no3_api_2
include common
include assay

begin
call prepare
call rinse_needle
x chamber
pump sample 4.8

tray no3_api_1
x vial
mix 20 5000
call collect 1 0.460 10000
read blank green 20000
call add_first
x rinse
call rinse_needle

tray no3_api_2
x vial
wait 3000
mix 12 5000
mix 15 5000
mix 20 5000
mix 25 5000
mix 30 5000
call stir_30 8 33
# Factory YMOT=5 uses 100 fewer falling edges than YMOT=2.
y down shorter 100
syringe 0.460
wait 10000
y home
x chamber
y down
syringe 0
call stir_30 2 20
y home
x rinse
timer 270000
call rinse_needle
x chamber
await
mix 20 10000
wait 5000
read final green 20000
# Marine multiplier 1.52 folded into slope (0.0646 / 1.52 = 0.0425).
result no3 mg/L absorbance blank final 0.136 0.0425 0 60
call clean_chamber 1 26
