derive_pll_clocks
derive_clock_uncertainty

set_false_path -from [get_ports {board_reset_n s3_reset_n}]

# AD9226 Rev-B guarantees 3.5--7 ns clock-to-data delay at DRVDD=3 V.
# These constraints omit board trace skew until the actual board pin map is
# supplied; they are sufficient for capacity exploration, not sign-off.
set_input_delay -clock [get_clocks *reference_to_30m*clk*] \
    -min 3.5 [get_ports {adc_data[*] adc_otr}]
set_input_delay -clock [get_clocks *reference_to_30m*clk*] \
    -max 7.0 [get_ports {adc_data[*] adc_otr}]
