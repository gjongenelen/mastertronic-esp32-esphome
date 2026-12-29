# V01.05.77 program 3, PO_RS_00.03.31. Standard range, PREVPAR = 0.
recipe Red Sea PO4 Pro
# Startup: Use Red Sea Phosphate Pro A and B, 0-0.200 mg/L. The 885 s reaction includes needle rinsing.
slot po4_rs_a
slot po4_rs_b
include common
include assay

begin
call prepare
call rinse_needle
x chamber
pump sample 10.8

tray po4_rs_a
x vial
mix 20 5000
call collect 1 0.350 3000
read blank red 20000
call add_first
x rinse
call rinse_needle

tray po4_rs_b
x vial
mix 20 10000
call collect 1 0.120 3000
y down
syringe 0
mix 20 10000
y home
timer 885000
x rinse
call rinse_needle
x chamber
await
mix 20 3000
wait 5000
read final red 20000
result po4 mg/L absorbance blank final 0.002 1.78 0 0.200
call clean_chamber 1 26
