/* Supra fitting wrapper for the production 576-point Q15 FFT core. */
`include "drm_fft576_q15.sv"

module drm_fft576_probe (
    input  wire        adc_clk,
    input  wire        reset_n,
    input  wire        sample_i_bit,
    input  wire        sample_q_bit,
    input  wire        sample_shift,
    input  wire        sample_valid,
    output wire        sample_ready,
    input  wire        stream_ready,
    output wire        stream_valid,
    output wire        stream_data,
    output wire        frame_done
);
    reg signed [15:0] sample_i;
    reg signed [15:0] sample_q;
    wire signed [15:0] fft_i;
    wire signed [15:0] fft_q;
    wire [9:0] fft_bin;

    /* Serial pins keep this fitting wrapper package-agnostic. The production
     * ADC ingress replaces these shift registers without changing the core. */
    always @(posedge adc_clk) begin
        if (sample_shift) begin
            sample_i <= {sample_i[14:0], sample_i_bit};
            sample_q <= {sample_q[14:0], sample_q_bit};
        end
    end

    drm_fft576_q15 fft (
        .clk(adc_clk), .reset_n(reset_n),
        .in_i(sample_i), .in_q(sample_q),
        .in_valid(sample_valid), .in_ready(sample_ready),
        .out_i(fft_i), .out_q(fft_q), .out_bin(fft_bin),
        .out_valid(stream_valid), .out_ready(stream_ready),
        .busy(), .frame_done(frame_done));

    /* Toggle-rich observation bit keeps both result components and the bin
     * counter live without spending 42 package pins on this fitting wrapper. */
    assign stream_data = ^fft_i ^ ^fft_q ^ ^fft_bin;
endmodule
