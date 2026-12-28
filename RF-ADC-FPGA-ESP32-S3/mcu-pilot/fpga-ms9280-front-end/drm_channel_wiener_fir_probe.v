/* Supra fitting wrapper for the programmable robust channel FIR. */
`include "drm_channel_wiener_fir_q15.sv"

module drm_channel_wiener_fir_probe (
    input  wire robust_clk,
    input  wire reset_n,
    input  wire mode_b,
    input  wire cfg_valid,
    output wire cfg_ready,
    input  wire data_i_bit,
    input  wire data_q_bit,
    input  wire data_shift,
    input  wire coefficient_valid,
    input  wire coefficient_last,
    input  wire pilot_valid,
    input  wire pilot_last,
    output wire pilot_ready,
    input  wire start,
    input  wire channel_ready,
    output wire channel_valid,
    output wire channel_data,
    output wire frame_done,
    output wire format_error
);
    reg signed [15:0] data_i;
    reg signed [15:0] data_q;
    wire signed [15:0] channel_i;
    wire signed [15:0] channel_q;
    wire signed [17:0] channel_i_q7;
    wire signed [17:0] channel_q_q7;
    wire [8:0] channel_carrier;
    wire coefficient_ready;
    wire start_ready;
    wire [8:0] carrier_count = mode_b ? 9'd207 : 9'd205;
    wire [7:0] pilot_count = mode_b ? 8'd104 : 8'd52;
    wire [3:0] tap_count = mode_b ? 4'd11 : 4'd6;

    always @(posedge robust_clk) begin
        if (data_shift) begin
            data_i <= {data_i[14:0], data_i_bit};
            data_q <= {data_q[14:0], data_q_bit};
        end
    end

    drm_channel_wiener_fir_q15 fir (
        .clk(robust_clk), .reset_n(reset_n),
        .cfg_valid(cfg_valid), .cfg_ready(cfg_ready),
        .cfg_carrier_count(carrier_count), .cfg_pilot_count(pilot_count),
        .cfg_tap_count(tap_count),
        .coeff_i(data_i), .coeff_q(data_q),
        .coeff_valid(coefficient_valid), .coeff_ready(coefficient_ready),
        .coeff_last(coefficient_last),
        .pilot_i_q7({data_i, 2'b0}), .pilot_q_q7({data_q, 2'b0}),
        .pilot_valid(pilot_valid), .pilot_ready(pilot_ready),
        .pilot_last(pilot_last), .start(start), .start_ready(start_ready),
        .out_i(channel_i), .out_q(channel_q),
        .out_i_q7(channel_i_q7), .out_q_q7(channel_q_q7),
        .out_carrier(channel_carrier), .out_valid(channel_valid),
        .out_ready(channel_ready), .frame_done(frame_done),
        .format_error(format_error));

    assign channel_data = ^channel_i ^ ^channel_q ^ ^channel_i_q7 ^
                          ^channel_q_q7 ^ ^channel_carrier;
endmodule
