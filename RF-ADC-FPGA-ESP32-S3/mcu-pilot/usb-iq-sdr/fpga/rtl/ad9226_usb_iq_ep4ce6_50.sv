/* Standalone AD9226 -> 792 kHz zero-IF -> 48-ksps I/Q sound-card image. */
module ad9226_usb_iq_ep4ce6_50 #(
    /* Two bits gives 12 dB of output gain. Full-scale ADC inputs can saturate
       this sensitive profile; SDR++/CDC rail counts make that visible. */
    parameter integer DIGITAL_GAIN_BITS = 2,
    parameter integer PANORAMA_MODE = 0,
    parameter [31:0] DEFAULT_PHASE_INCREMENT = 32'd113387137
) (
    input  wire        ref_clk,
    input  wire        board_reset_n,
    input  wire [1:0]  adc_ground_guard,
    input  wire [11:0] adc_data,
    input  wire        adc_otr,
    output wire        adc_clk_out,
    output wire        s3_bclk,
    output wire        s3_data,
    output wire        s3_ws,
    input  wire        tune_uart_rx,
    output wire        clock_locked,
    output wire [4:0]  status_led_n
);
    /* Power-up center; runtime commands replace this atomically. */
    wire sample_clk;
    cyclone4_clocking #(.REFERENCE_HZ(50000000)) clock_generator (
        .ref_clk(ref_clk), .sample_clk(sample_clk), .locked(clock_locked));
    assign adc_clk_out = sample_clk;

    reg [7:0] reset_pipe = 0;
    wire reset_n = reset_pipe[7];
    wire reset_source_n = clock_locked & board_reset_n;
    always @(posedge sample_clk or negedge reset_source_n) begin
        if (!reset_source_n) reset_pipe <= 0;
        else reset_pipe <= {reset_pipe[6:0], 1'b1};
    end

    wire [31:0] phase_increment;
    wire tune_valid;
    wire tune_crc_error;
    uart_tune_rx #(
        .CLOCK_HZ(30000000), .BAUD(1000000),
        .DEFAULT_PHASE_INCREMENT(DEFAULT_PHASE_INCREMENT)
    ) tuning (
        .clk(sample_clk), .reset_n(reset_n), .uart_rx(tune_uart_rx),
        .phase_increment(phase_increment), .tune_valid(tune_valid),
        .crc_error(tune_crc_error));

    localparam integer UNITY_OUTPUT_SHIFT = 57;
    localparam integer CIC_OUTPUT_SHIFT =
        UNITY_OUTPUT_SHIFT - DIGITAL_GAIN_BITS;
    wire signed [15:0] ddc_i;
    wire signed [15:0] ddc_q;
    wire ddc_valid;
    wire ddc_ready;
    wire signed [15:0] iq_i;
    wire signed [15:0] iq_q;
    wire iq_valid;
    wire iq_ready;
    wire [31:0] otr_count;
    wire otr_sticky;
    wire ddc_overrun;
    ad9226_ddc_48k #(
        .ADC_WIDTH(12),
        .CIC_DECIMATION(625),
        .CIC_STAGES(5),
        .CIC_WIDTH(74),
        .CIC_OUTPUT_SHIFT(CIC_OUTPUT_SHIFT)
    ) ddc (
        .clk(sample_clk), .reset_n(reset_n), .adc_data(adc_data),
        .adc_otr(adc_otr), .phase_increment(phase_increment),
        .iq_i(ddc_i), .iq_q(ddc_q), .iq_valid(ddc_valid),
        .iq_ready(ddc_ready), .otr_count(otr_count),
        .otr_sticky(otr_sticky), .output_overrun(ddc_overrun));

    complex_channel_fir_63 #(.PANORAMA_MODE(PANORAMA_MODE)) channel_filter (
        .clk(sample_clk), .reset_n(reset_n),
        .sample_i(ddc_i), .sample_q(ddc_q),
        .sample_valid(ddc_valid), .sample_ready(ddc_ready),
        .filtered_i(iq_i), .filtered_q(iq_q),
        .filtered_valid(iq_valid), .filtered_ready(iq_ready));

    wire frame_done;
    wire link_underrun;
    iq_i2s_tx link (
        .clk(sample_clk), .reset_n(reset_n),
        .sample_i(iq_i), .sample_q(iq_q),
        .sample_valid(iq_valid), .sample_ready(iq_ready),
        .bclk(s3_bclk), .ws(s3_ws), .data(s3_data),
        .frame_done(frame_done), .underrun(link_underrun));

    fpga_status_leds status (
        .clk(sample_clk), .reset_n(reset_n), .adc_data(adc_data),
        .adc_otr(adc_otr), .otr_sticky(otr_sticky),
        .ddc_overrun(ddc_overrun), .fft_overflow(1'b0),
        .format_error(link_underrun | (|adc_ground_guard)),
        .frame_done(frame_done),
        .led_n(status_led_n));

    wire unused = ^otr_count ^ tune_valid ^ tune_crc_error ^
                  ^phase_increment;
endmodule
