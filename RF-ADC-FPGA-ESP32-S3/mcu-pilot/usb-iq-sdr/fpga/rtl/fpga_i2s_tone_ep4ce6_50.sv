/* Isolation gate 2: deterministic PCM tone over the physical FPGA->S3 I2S. */
module pcm_sine_1khz (
    input  wire               clk,
    input  wire               reset_n,
    input  wire               advance,
    output reg signed [15:0]  sample
);
    reg [5:0] phase;

    function automatic signed [15:0] sine_sample;
        input [5:0] index;
        begin
            case (index)
                 0: sine_sample =      0;  1: sine_sample =   1566;
                 2: sine_sample =   3106;  3: sine_sample =   4592;
                 4: sine_sample =   6000;  5: sine_sample =   7305;
                 6: sine_sample =   8485;  7: sine_sample =   9518;
                 8: sine_sample =  10392;  9: sine_sample =  11087;
                10: sine_sample =  11591; 11: sine_sample =  11897;
                12: sine_sample =  12000; 13: sine_sample =  11897;
                14: sine_sample =  11591; 15: sine_sample =  11087;
                16: sine_sample =  10392; 17: sine_sample =   9518;
                18: sine_sample =   8485; 19: sine_sample =   7305;
                20: sine_sample =   6000; 21: sine_sample =   4592;
                22: sine_sample =   3106; 23: sine_sample =   1566;
                24: sine_sample =       0; 25: sine_sample = -16'sd1566;
                26: sine_sample = -16'sd3106; 27: sine_sample = -16'sd4592;
                28: sine_sample = -16'sd6000; 29: sine_sample = -16'sd7305;
                30: sine_sample = -16'sd8485; 31: sine_sample = -16'sd9518;
                32: sine_sample = -16'sd10392; 33: sine_sample = -16'sd11087;
                34: sine_sample = -16'sd11591; 35: sine_sample = -16'sd11897;
                36: sine_sample = -16'sd12000; 37: sine_sample = -16'sd11897;
                38: sine_sample = -16'sd11591; 39: sine_sample = -16'sd11087;
                40: sine_sample = -16'sd10392; 41: sine_sample = -16'sd9518;
                42: sine_sample = -16'sd8485; 43: sine_sample = -16'sd7305;
                44: sine_sample = -16'sd6000; 45: sine_sample = -16'sd4592;
                46: sine_sample = -16'sd3106; 47: sine_sample = -16'sd1566;
                default: sine_sample = 0;
            endcase
        end
    endfunction

    wire [5:0] next_phase = phase == 6'd47 ? 6'd0 : phase + 1'b1;
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            phase <= 0;
            sample <= 0;
        end else if (advance) begin
            phase <= next_phase;
            sample <= sine_sample(next_phase);
        end
    end
endmodule

module fpga_i2s_tone_core (
    input  wire       clk,
    input  wire       reset_n,
    output wire       bclk,
    output wire       ws,
    output wire       data,
    output wire       frame_done,
    output wire       underrun
);
    wire signed [15:0] tone;
    wire sample_ready;

    pcm_sine_1khz generator (
        .clk(clk), .reset_n(reset_n), .advance(sample_ready), .sample(tone));
    iq_i2s_tx serializer (
        .clk(clk), .reset_n(reset_n),
        .sample_i(tone), .sample_q(tone),
        .sample_valid(1'b1), .sample_ready(sample_ready),
        .bclk(bclk), .ws(ws), .data(data),
        .frame_done(frame_done), .underrun(underrun));
endmodule

module fpga_i2s_tone_ep4ce6_50 (
    input  wire       ref_clk,
    input  wire [1:0] adc_ground_guard,
    output wire       s3_bclk,
    output wire       s3_data,
    output wire       s3_ws,
    output wire       clock_locked,
    output wire [4:0] status_led_n
);
    wire sample_clk;
    cyclone4_clocking #(.REFERENCE_HZ(50000000)) clock_generator (
        .ref_clk(ref_clk), .sample_clk(sample_clk), .locked(clock_locked));

    reg [7:0] reset_pipe = 0;
    wire reset_n = reset_pipe[7];
    /* Keep this isolation image independent of board and S3 reset wiring.
       PLL lock safely holds the fabric reset until the generated clock is
       stable. */
    wire reset_source_n = clock_locked;
    always @(posedge sample_clk or negedge reset_source_n) begin
        if (!reset_source_n) reset_pipe <= 0;
        else reset_pipe <= {reset_pipe[6:0], 1'b1};
    end

    wire frame_done;
    wire underrun;
    fpga_i2s_tone_core tone_link (
        .clk(sample_clk), .reset_n(reset_n),
        .bclk(s3_bclk), .ws(s3_ws), .data(s3_data),
        .frame_done(frame_done), .underrun(underrun));

    /* On this diagnostic image, ADC-active/OK LEDs indicate tone-link
       activity/health; the red fault LED means serializer underrun. */
    fpga_status_leds status (
        .clk(sample_clk), .reset_n(reset_n),
        .adc_data({11'b0, s3_data}), .adc_otr(1'b0), .otr_sticky(1'b0),
        .ddc_overrun(1'b0), .fft_overflow(1'b0),
        .format_error(underrun | (|adc_ground_guard)),
        .frame_done(frame_done),
        .led_n(status_led_n));
endmodule
