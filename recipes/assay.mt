# Wash the chamber twice before the needle rinse.
block prepare
  call empty_at_rinse
  x chamber
  call flush_chamber 2 3000 24
  x rinse
end

# After stirring the selected vial, collect a dose and park ABOVE Chamber.
# Some tests take an optical reference before lowering the needle there.
block collect amount hold
  require vial home
  y down
  syringe $amount
  wait $hold
  y home
  x chamber
end

block add_first
  require chamber home
  y down
  syringe 0
  y home
  mix 20 10000
end

# Repeat in bounded drives for long mixing periods.
block stir_30 power
  mix $power 30000
end

block clean_chamber drain
  require chamber home
  pump c $drain
  call flush_chamber 3 5000 26
end
