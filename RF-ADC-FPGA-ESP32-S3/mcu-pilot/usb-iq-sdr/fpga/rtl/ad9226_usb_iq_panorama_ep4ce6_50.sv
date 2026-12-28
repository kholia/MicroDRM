/*
 * Wide-view Baby SDR image.
 *
 * The 789-kHz center puts 778 and 800 kHz at +/-11 kHz.  The underlying
 * 48-ksps complex transport still exposes a 48-kHz waterfall, while the
 * compensated FPGA channel guarantees the useful central 22.4 kHz.
 */
module ad9226_usb_iq_panorama_ep4ce6_50 (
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
    /* round(789000 * 2^32 / 30000000) */
    localparam [31:0] TUNE_789_KHZ = 32'd112957640;

    ad9226_usb_iq_ep4ce6_50 #(
        .DIGITAL_GAIN_BITS(2),
        .PANORAMA_MODE(1),
        .DEFAULT_PHASE_INCREMENT(TUNE_789_KHZ)
    ) receiver (
        .ref_clk(ref_clk), .board_reset_n(board_reset_n),
        .adc_ground_guard(adc_ground_guard), .adc_data(adc_data),
        .adc_otr(adc_otr), .adc_clk_out(adc_clk_out),
        .s3_bclk(s3_bclk), .s3_data(s3_data), .s3_ws(s3_ws),
        .tune_uart_rx(tune_uart_rx), .clock_locked(clock_locked),
        .status_led_n(status_led_n));
endmodule
