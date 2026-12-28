derive_pll_clocks
derive_clock_uncertainty
create_clock -name ref_clk -period 20.000 [get_ports {ref_clk}]
set_false_path -from [get_ports {board_reset_n adc_ground_guard[*] tune_uart_rx}]
# AD9226 Rev-B clock-to-data limits; add measured PCB skew before production.
set_input_delay -clock [get_clocks *reference_to_30m*clk*] -min 3.5 \
    [get_ports {adc_data[*] adc_otr}]
set_input_delay -clock [get_clocks *reference_to_30m*clk*] -max 7.0 \
    [get_ports {adc_data[*] adc_otr}]
