load_package device
foreach part [get_part_list -family "Cyclone IV E" -device EP4CE6] {
    puts $part
}
