/* Supra fitting wrapper for Mode-A Q15 linear channel interpolation. */
`include "drm_channel_linear_freq_q15.sv"

module drm_channel_linear_freq_probe (
    input  wire pilot_clk,
    input  wire reset_n,
    input  wire pilot_i_bit,
    input  wire pilot_q_bit,
    input  wire pilot_shift,
    input  wire pilot_valid,
    input  wire pilot_last,
    output wire pilot_ready,
    input  wire channel_ready,
    output wire channel_valid,
    output wire channel_data,
    output wire frame_done,
    output wire format_error
);
    reg signed [15:0] pilot_i;
    reg signed [15:0] pilot_q;
    wire signed [15:0] channel_i;
    wire signed [15:0] channel_q;
    wire [7:0] channel_carrier;

    always @(posedge pilot_clk) begin
        if (pilot_shift) begin
            pilot_i <= {pilot_i[14:0], pilot_i_bit};
            pilot_q <= {pilot_q[14:0], pilot_q_bit};
        end
    end

    drm_channel_linear_freq_q15 interpolator (
        .clk(pilot_clk), .reset_n(reset_n),
        .in_i(pilot_i), .in_q(pilot_q), .in_valid(pilot_valid),
        .in_ready(pilot_ready), .in_last(pilot_last),
        .out_i(channel_i), .out_q(channel_q),
        .out_carrier(channel_carrier), .out_valid(channel_valid),
        .out_ready(channel_ready), .frame_done(frame_done),
        .format_error(format_error));

    assign channel_data = ^channel_i ^ ^channel_q ^ ^channel_carrier;
endmodule
