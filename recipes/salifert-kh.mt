# Mastertronic V01.05.77, program 6 (standard range). Supervised trial.
# Volumes in mL, times in ms. Reagent IDs resolve against the vial inventory.
recipe Salifert KH
# Startup: Empty the syringe at Rinse and drain B + C. The ESP32 fills both supply lines before the chamber washes.
slot kh_ind
slot kh_reagent
include common
include assay

begin
call prepare
call rinse_needle
x chamber

# Reference and indicator readings.
pump sample 7.8
read blank red 15000
tray kh_ind
call draw_to_chamber 1 0.220
syringe 0
y home
mix 20 5000
read dyed red 15000
threshold endpoint blank dyed 0.588

# Rinse between reagents. Index the tray with Y raised.
x rinse
call rinse_needle
tray kh_reagent
call draw_to_chamber 1 0.800
syringe 0
mix 20 5000
y home
call draw_to_chamber 1 0.800

# The 10 uL increment is a trial setting. Verify it on the machine.
read level red 1000
until level above endpoint 79
  dispense 0.010
  mix 20 3000
  wait 3000
  read level red 1000
end
# offset + gain * (pivot - actual remaining volume), then range check.
result kh dKH remaining 0.790 7.70 6.08 6.08 12.16

# Measure before returning the remaining titrant to its source.
return_remaining
x rinse
call rinse_needle
x chamber
pump c 14
call flush_chamber 3 5000 26
