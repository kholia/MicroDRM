create_clock -name adc_capture -period 32.552083 [get_ports {clk}]

# Shared external ADC/FPGA clock. The published clock-to-data is 25 ns
# typical; characterize these provisional bounds on the physical fixture.
set_input_delay -clock adc_capture -min 23.0 [get_ports {adc_data[*] adc_otr}]
set_input_delay -clock adc_capture -max 27.0 [get_ports {adc_data[*] adc_otr}]

# S3 control inputs cross through synchronizers in the top-level RTL.
set_false_path -from [get_ports {spi_ready rst}]
