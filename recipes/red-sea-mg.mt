# V01.05.77 program 2, MG_RS_01.00.02_new
recipe Red Sea Mg
# Startup: Standard marine magnesium. Red Sea A, B and C. Verify a 3.8 mL sample.
slot mg_rs_a
slot mg_rs_b
slot mg_rs_c
include common
include assay

begin
call prepare
call rinse_needle
x chamber
pump sample 3.8

# Five portions of A. The syringe values are absolute positions.
tray mg_rs_a
x vial
mix 20 5000
call collect 1 0.520 5000
y down
syringe 0.400
mix 20 15000
syringe 0.300
mix 20 15000
syringe 0.200
mix 20 15000
syringe 0.100
mix 20 15000
syringe 0
mix 20 15000
y home
x rinse
call rinse_needle

tray mg_rs_b
x vial
mix 20 3000
call collect 1 0.500 5000
call add_first
x rinse
call rinse_needle

# Reference BEFORE adding C. Add two charges, then titrate from the third.
tray mg_rs_c
x vial
call collect 1 0.510 5000
mix 20 3000
read start red 15000
fraction endpoint start 0.30
y down
syringe 0
y home
mix 20 5000
x vial
call collect 1 0.510 5000
y down
syringe 0
y home
mix 20 5000
x vial
call collect 1 0.600 5000
y down
read level red 1000
until level below endpoint 60
  dispense 0.010
  mix 20 3000
  wait 3000
  read level red 1000
end
result mg mg/L remaining 0.600 1000 1000 1000 1600
return_remaining
x rinse
call rinse_needle
x chamber
call clean_chamber 1 14
