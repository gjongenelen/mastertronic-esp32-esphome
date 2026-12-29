# Reusable wash cycles. All volumes are mL, all times are ms.
# Pump A supplies rinse water. B empties Rinse. C empties Chamber.
block rinse_start
  require rinse home
  pump b 10
  y down
end

# The empty stroke runs B and leaves Rinse ready for the next fill.
block rinse_bath fill
  require rinse down
  pump a 7
  syringe $fill
  wait 5000
  pump b 10
  syringe 0 drain
end

# Keep the single-bath entry point for recipes that request one stroke.
block rinse_stroke fill
  call rinse_start
  call rinse_bath 1 $fill
  y home
end

# Lower once for both fresh baths, then raise after the final drain.
block rinse_needle
  call rinse_start
  call rinse_bath 2 0.800
  y home
end

# Expel any previous contents before touching fresh rinse water.
block discard_at_rinse
  y home
  x rinse
  pump b 10
  y down
  syringe 0 drain
  y home
end

block flush_chamber mix_ms drain
  require chamber home
  pump sample 11
  mix 20 $mix_ms
  pump c $drain
end

# Select the vial first. Finish at Chamber with Y down.
block draw_to_chamber amount
  x vial
  mix 20 3000
  y down
  syringe $amount
  wait 3000
  y home
  x chamber
  y down
end

# The previous run may have left the needle down at an unknown station.
block empty_at_rinse
  y home
  x rinse
  y down
  syringe 0
  y home
end
