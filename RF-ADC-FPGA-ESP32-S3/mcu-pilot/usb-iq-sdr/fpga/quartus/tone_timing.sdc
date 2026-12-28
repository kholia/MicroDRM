create_clock -name ref_clk -period 20.000 [get_ports {ref_clk}]
derive_pll_clocks
derive_clock_uncertainty

# The I2S pins are source-synchronous outputs registered in the 30 MHz
# domain.  Each value is held for hundreds of nanoseconds; these constraints
# still require a deliberately conservative 10 ns clock-to-pin path.
set sample_clock [get_clocks *reference_to_30m*clk*]
set_max_delay 10.000 -from $sample_clock \
    -to [get_ports {s3_bclk s3_ws s3_data}]
set_min_delay 0.000 -from $sample_clock \
    -to [get_ports {s3_bclk s3_ws s3_data}]

# Lock/LEDs are human diagnostics, not synchronous interfaces sampled by
# another device.  This isolation image intentionally has no external reset.
set_false_path -to [get_ports {clock_locked status_led_n[*]}]
set_false_path -from [get_ports {adc_ground_guard[*]}]
