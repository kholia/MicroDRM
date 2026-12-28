create_clock -name fpga_clk -period 32.552 [get_ports {fpga_clk}]
create_generated_clock -name adc_clk -source [get_ports {fpga_clk}] \
    -divide_by 1 [get_ports {adc_clk_out}]

# MS9280 v1.3 specifies 25 ns typical clock-to-data but no guaranteed min/max.
# These provisional constraints reserve 2 ns for board skew and uncertainty.
# They MUST be replaced with bench-characterized limits before PCB sign-off.
set_input_delay -clock fpga_clk -max 27.0 [get_ports {adc_data[*] adc_otr}]
set_input_delay -clock fpga_clk -min 23.0 [get_ports {adc_data[*] adc_otr}]
set_output_delay -clock fpga_clk -max 2.0 [get_ports {adc_clk_out}]

# S3 SPI slave samples on rising DCLK; data changes only on falling DCLK.
# DCLK is 7.68 MHz, so this conservative external interface budget is ample.
set_output_delay -clock fpga_clk -max 8.0 [get_ports {s3_data s3_cs_n s3_dclk}]
