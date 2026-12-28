/* HardwareRX AG16KL144A production-board wrapper.
 * Pin provenance: updated Pico-Dev-iCE.kicad_sch netlist, 2026-09-04.
 */
`include "ms9280_ddc_24k.sv"
`include "ddc_iq_spi_tx.sv"

module ms9280_ddc_ag16k (
    input  wire       fpga_clk,
    input  wire [9:0] adc_data,
    input  wire       adc_otr,
    output wire       adc_clk_out,
    inout  wire       s3_dclk,
    inout  wire       s3_data,
    output wire       s3_cs_n
);
    localparam [31:0] TUNE_778_KHZ = 32'd108772284;
    reg [7:0] power_on_reset = 0;
    wire reset_n = power_on_reset[7];
    always @(posedge fpga_clk)
        power_on_reset <= {power_on_reset[6:0], 1'b1};

    /* DCLK and DATA0 configure the FPGA before becoming transport outputs.
       Leave both pins high impedance for just over 1 ms after user-mode logic
       starts, giving the S3 loader time to remove its SPI master and release
       the GPIOs. This prevents a brief but electrically unsafe bus fight. */
    reg [14:0] transport_handoff = 0;
    wire transport_enabled = &transport_handoff;
    always @(posedge fpga_clk)
        if (!reset_n)
            transport_handoff <= 0;
        else if (!transport_enabled)
            transport_handoff <= transport_handoff + 1'b1;

    /* The ADC sees this edge through R29. Its 25 ns typical data-valid delay
       leaves approximately 7.55 ns before the following FPGA rising edge. */
    assign adc_clk_out = fpga_clk;

    wire signed [15:0] iq_i;
    wire signed [15:0] iq_q;
    wire iq_valid;
    wire iq_ready;
    wire [31:0] otr_count;
    wire otr_sticky;
    wire output_overrun;
    ms9280_ddc_24k ddc (
        .clk(fpga_clk), .reset_n(reset_n),
        .adc_data(adc_data), .adc_otr(adc_otr),
        .phase_increment(TUNE_778_KHZ), .clear_status(1'b0),
        .iq_i(iq_i), .iq_q(iq_q), .iq_valid(iq_valid), .iq_ready(iq_ready),
        .otr_count(otr_count), .otr_sticky(otr_sticky),
        .output_overrun(output_overrun));

    wire transport_dclk;
    wire transport_data;
    wire transport_cs_n;
    ddc_iq_spi_tx #(.DIVIDER(4)) transport (
        .clk(fpga_clk), .reset_n(reset_n && transport_enabled),
        .iq_i(iq_i), .iq_q(iq_q),
        .flags({6'b0, output_overrun, otr_sticky}),
        .iq_valid(iq_valid), .iq_ready(iq_ready),
        .spi_clk(transport_dclk), .spi_data(transport_data),
        .spi_cs_n(transport_cs_n));

    assign s3_dclk = transport_enabled ? transport_dclk : 1'bz;
    assign s3_data = transport_enabled ? transport_data : 1'bz;
    assign s3_cs_n = transport_enabled ? transport_cs_n : 1'b1;

    wire unused = ^otr_count;
endmodule
