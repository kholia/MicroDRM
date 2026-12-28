create_clock -name adc_capture -period 32.552083 [get_ports {clk}]

# The MS9280 specifies 25 ns typical clock-to-data. These provisional
# delays assume one external oscillator drives both the ADC and FPGA.
set_input_delay -clock adc_capture -min 23.0 [get_ports {adc_data[*] adc_otr}]
set_input_delay -clock adc_capture -max 27.0 [get_ports {adc_data[*] adc_otr}]
