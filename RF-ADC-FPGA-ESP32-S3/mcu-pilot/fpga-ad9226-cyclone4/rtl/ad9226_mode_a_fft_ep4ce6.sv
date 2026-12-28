/* AD9226/JTAG Cyclone-IV wrapper around the validated DFT1 front end. */
module ad9226_mode_a_fft_ep4ce6 #(
    parameter integer REFERENCE_HZ = 27000000,
    parameter integer ADC_TWOS_COMPLEMENT = 0
) (
    input  wire        ref_clk,
    input  wire        board_reset_n,
    input  wire        s3_reset_n,
    input  wire [11:0] adc_data,
    input  wire        adc_otr,
    output wire        adc_clk_out,
    output wire        s3_dclk,
    output wire        s3_data,
    output wire        s3_cs_n,
    output wire        clock_locked,
    output wire [4:0]  status_led_n
);
    /* round(778000 * 2^32 / 30000000) */
    localparam [31:0] TUNE_778_KHZ = 32'd111382819;

    wire sample_clk;
    cyclone4_clocking #(.REFERENCE_HZ(REFERENCE_HZ)) clock_generator (
        .ref_clk(ref_clk), .sample_clk(sample_clk), .locked(clock_locked));
    assign adc_clk_out = sample_clk;

    reg [7:0] reset_pipe = 0;
    wire reset_n = reset_pipe[7];
    wire reset_source_n = clock_locked & board_reset_n & s3_reset_n;
    always @(posedge sample_clk or negedge reset_source_n) begin
        if (!reset_source_n) reset_pipe <= 0;
        else reset_pipe <= {reset_pipe[6:0], 1'b1};
    end

    /* Preserve the proven ten-bit DDC numerical contract for the first fit.
       Straight binary becomes offset binary unchanged. For two's complement,
       flipping the sign bit performs the conversion before dropping 2 LSBs. */
    wire [11:0] adc_offset_binary = ADC_TWOS_COMPLEMENT
        ? {~adc_data[11], adc_data[10:0]} : adc_data;
    wire [9:0] adc_data_10 = adc_offset_binary[11:2];

    wire signed [15:0] iq_i, iq_q;
    wire iq_valid, iq_ready;
    wire [31:0] otr_count;
    wire otr_sticky, ddc_overrun;
    /* Three CIC stages give about 57 dB rejection at the nearest 48-ksps
       alias edge.  That matches the retained 10-bit ADC path's noise floor
       while saving four full-rate 72-bit accumulators. */
    ms9280_ddc_24k #(
        .CIC_DECIMATION(625), .CIC_STAGES(3), .CIC_WIDTH(54),
        .CIC_OUTPUT_SHIFT(37)
    ) ddc (
        .clk(sample_clk), .reset_n(reset_n), .adc_data(adc_data_10),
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
    drm_mode_a_fft_streaming_frontend frontend (
        .clk(sample_clk), .reset_n(reset_n),
        .iq_i(iq_i), .iq_q(iq_q), .iq_valid(iq_valid), .iq_ready(iq_ready),
        .carrier_i(carrier_i), .carrier_q(carrier_q),
        .carrier_index(carrier_index), .carrier_k(carrier_k),
        .symbol_sequence(symbol_sequence), .carrier_valid(carrier_valid),
        .carrier_ready(carrier_ready), .carrier_first(carrier_first),
        .carrier_last(carrier_last), .timing_locked(timing_locked),
        .timing_end_phase(), .overflow(fft_overflow));

    wire frame_done, format_error;
    drm_mode_a_fft_spi_link link (
        .clk(sample_clk), .reset_n(reset_n),
        .carrier_i(carrier_i), .carrier_q(carrier_q),
        .carrier_index(carrier_index), .symbol_sequence(symbol_sequence),
        .carrier_valid(carrier_valid), .carrier_ready(carrier_ready),
        .carrier_first(carrier_first), .carrier_last(carrier_last),
        .spi_clk(s3_dclk), .spi_data(s3_data), .spi_cs_n(s3_cs_n),
        .frame_done(frame_done), .format_error(format_error));

    fpga_status_leds status (
        .clk(sample_clk), .reset_n(reset_n), .adc_data(adc_data),
        .adc_otr(adc_otr), .otr_sticky(otr_sticky),
        .ddc_overrun(ddc_overrun), .fft_overflow(fft_overflow),
        .format_error(format_error), .frame_done(frame_done),
        .led_n(status_led_n));

    wire unused = ^{otr_count, carrier_k, timing_locked};
endmodule

module ad9226_mode_a_fft_ep4ce6_27 (
    input wire ref_clk, input wire board_reset_n, input wire s3_reset_n,
    input wire [11:0] adc_data, input wire adc_otr,
    output wire adc_clk_out, output wire s3_dclk, output wire s3_data,
    output wire s3_cs_n, output wire clock_locked,
    output wire [4:0] status_led_n
);
    ad9226_mode_a_fft_ep4ce6 #(.REFERENCE_HZ(27000000)) impl (.*);
endmodule

module ad9226_mode_a_fft_ep4ce6_50 (
    input wire ref_clk, input wire board_reset_n, input wire s3_reset_n,
    input wire [11:0] adc_data, input wire adc_otr,
    output wire adc_clk_out, output wire s3_dclk, output wire s3_data,
    output wire s3_cs_n, output wire clock_locked,
    output wire [4:0] status_led_n
);
    ad9226_mode_a_fft_ep4ce6 #(.REFERENCE_HZ(50000000)) impl (.*);
endmodule
