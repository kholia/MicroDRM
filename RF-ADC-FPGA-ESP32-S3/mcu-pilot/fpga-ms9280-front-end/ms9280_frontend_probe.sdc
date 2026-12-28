# MS9280 sample clock: 30.72 MHz.  This makes 30.72M / 128 / 10 = 24 ksps.
create_clock -name adc_clk -period 32.552 [get_ports {adc_clk}]
