/* Fit-qualified autonomous MS9280 -> DDC -> Mode-A CP sync -> FFT core.
 *
 * This wrapper deliberately exposes a tiny diagnostic stream rather than a
 * provisional wire protocol.  The production wrapper adds the separately
 * verified S3 transaction layer after this complete core passes timing/fit.
 */
`include "ms9280_ddc_24k.sv"

module ms9280_mode_a_fft_probe (
    input  wire       fpga_clk,
    input  wire [9:0] adc_data,
    input  wire       adc_otr,
    output wire       adc_clk_out,
    output wire       carrier_valid,
    output wire       carrier_i_bit,
    output wire       carrier_q_bit,
    output wire       timing_locked,
    output wire       overflow
);
    localparam [31:0] TUNE_778_KHZ = 32'd108772284;
    reg [7:0] power_on_reset = 0;
    wire reset_n = power_on_reset[7];
    always @(posedge fpga_clk)
        power_on_reset <= {power_on_reset[6:0], 1'b1};
    assign adc_clk_out = fpga_clk;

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
    wire carrier_first, carrier_last;
    wire fft_overflow;
    drm_mode_a_fft_frontend frontend (
        .clk(fpga_clk), .reset_n(reset_n),
        .iq_i(iq_i), .iq_q(iq_q), .iq_valid(iq_valid), .iq_ready(iq_ready),
        .carrier_i(carrier_i), .carrier_q(carrier_q),
        .carrier_index(carrier_index), .carrier_k(carrier_k),
        .symbol_sequence(symbol_sequence), .carrier_valid(carrier_valid),
        .carrier_ready(1'b1), .carrier_first(carrier_first),
        .carrier_last(carrier_last), .timing_locked(timing_locked),
        .timing_end_phase(), .overflow(fft_overflow));

    assign carrier_i_bit = carrier_i[15];
    assign carrier_q_bit = carrier_q[15];
    assign overflow = ddc_overrun | fft_overflow;
    wire unused = ^{otr_count, otr_sticky, carrier_index, carrier_k,
                    symbol_sequence, carrier_first, carrier_last};
endmodule
