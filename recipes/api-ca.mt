# V01.05.77 program 1, CA_API_00.03.29
recipe API Ca
# Startup: Marine calcium. API Calcium 1 and 2. Verify vial stir bars and a 4.8 mL sample.
slot ca_api_1
slot ca_api_2
include common
include assay

begin
call prepare
call rinse_needle
x chamber
pump sample 4.8

tray ca_api_1
x vial
mix 20 10000
call collect 1 0.460 3000
call add_first
x rinse
call rinse_needle

tray ca_api_2
x vial
wait 3000
mix 10 5000
mix 15 10000
mix 17 30000
call collect 1 0.620 3000
y down
syringe 0
mix 20 5000
y home
read start red 15000
require_above start 600
fraction endpoint start 0.22

# The same vial supplies the titration charge. Stop below 22% of start.
x vial
mix 10 3000
mix 15 10000
mix 17 20000
call collect 1 0.520 3000
y down
read level red 1000
until level below endpoint 52
  dispense 0.010
  mix 20 3000
  wait 3000
  read level red 1000
end
result ca mg/L remaining 0.520 497 303 303 561.44
return_remaining
x rinse
call rinse_needle
x chamber
call clean_chamber 1 14
