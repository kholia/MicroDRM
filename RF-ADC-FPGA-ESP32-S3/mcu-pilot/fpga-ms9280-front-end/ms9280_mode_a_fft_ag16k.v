/* Production AG16KL144A image: MS9280 -> 24k DDC -> Mode-A timing/FFT -> S3. */
`include "ms9280_ddc_24k.sv"

module ms9280_mode_a_fft_ag16k (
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
    assign adc_clk_out = fpga_clk;

    reg [14:0] transport_handoff = 0;
    wire transport_enabled = &transport_handoff;
    always @(posedge fpga_clk)
        if (!reset_n) transport_handoff <= 0;
        else if (!transport_enabled)
            transport_handoff <= transport_handoff + 1'b1;

    wire signed [15:0] iq_i, iq_q;
    wire iq_valid, iq_ready;
    wire [31:0] otr_count;
    wire otr_sticky, ddc_overrun;
    ms9280_ddc_24k ddc (
        .clk(fpga_clk), .reset_n(reset_n), .adc_data(adc_data),
        .adc_otr(adc_otr), .phase_increment(TUNE_778_KHZ),
        .clear_status(1'b0), .iq_i(iq_i), .iq_q(iq_q),
        .iq_valid(iq_valid), .iq_ready(iq_ready), .otr_count(otr_count),
        .otr_sticky(otr_sticky), .output_overrun(ddc_overrun));

    wire signed [15:0] carrier_i, carrier_q;
    wire [8:0] carrier_index;
    wire signed [9:0] carrier_k;
    wire [31:0] symbol_sequence;
    wire carrier_valid, carrier_ready, carrier_first, carrier_last;
    wire timing_locked, fft_overflow;
    drm_mode_a_fft_frontend frontend (
        .clk(fpga_clk), .reset_n(reset_n),
        .iq_i(iq_i), .iq_q(iq_q), .iq_valid(iq_valid), .iq_ready(iq_ready),
        .carrier_i(carrier_i), .carrier_q(carrier_q),
        .carrier_index(carrier_index), .carrier_k(carrier_k),
        .symbol_sequence(symbol_sequence), .carrier_valid(carrier_valid),
        .carrier_ready(carrier_ready), .carrier_first(carrier_first),
        .carrier_last(carrier_last), .timing_locked(timing_locked),
        .timing_end_phase(), .overflow(fft_overflow));

    wire transport_dclk, transport_data, transport_cs_n;
    wire transport_done, transport_error;
    drm_mode_a_fft_spi_link link (
        .clk(fpga_clk), .reset_n(reset_n && transport_enabled),
        .carrier_i(carrier_i), .carrier_q(carrier_q),
        .carrier_index(carrier_index), .symbol_sequence(symbol_sequence),
        .carrier_valid(carrier_valid), .carrier_ready(carrier_ready),
        .carrier_first(carrier_first), .carrier_last(carrier_last),
        .spi_clk(transport_dclk), .spi_data(transport_data),
        .spi_cs_n(transport_cs_n), .frame_done(transport_done),
        .format_error(transport_error));

    assign s3_dclk = transport_enabled ? transport_dclk : 1'bz;
    assign s3_data = transport_enabled ? transport_data : 1'bz;
    assign s3_cs_n = transport_enabled ? transport_cs_n : 1'b1;
    wire unused = ^{otr_count, otr_sticky, ddc_overrun, carrier_k,
                    timing_locked, fft_overflow, transport_done,
                    transport_error};
endmodule
