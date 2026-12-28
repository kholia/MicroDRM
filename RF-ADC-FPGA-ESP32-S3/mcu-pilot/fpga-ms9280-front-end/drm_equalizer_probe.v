/* Supra fitting wrapper for the iterative fixed-point equalizer. */
`include "drm_equalizer_q8.sv"

module drm_equalizer_probe (
    input  wire equalizer_clk,
    input  wire reset_n,
    input  wire received_bit,
    input  wire channel_bit,
    input  wire data_shift,
    input  wire cell_valid,
    output wire cell_ready,
    input  wire result_ready,
    output wire result_valid,
    output wire result_data,
    output wire zero_channel
);
    reg signed [15:0] received_i, received_q;
    reg signed [17:0] channel_i_q7, channel_q_q7;
    wire signed [15:0] signal_i_q8, signal_q_q8;
    wire [15:0] channel_mag_q8;
    wire [8:0] out_carrier;

    always @(posedge equalizer_clk) begin
        if (data_shift) begin
            received_i <= {received_i[14:0], received_bit};
            received_q <= {received_q[14:0], received_i[15]};
            channel_i_q7 <= {channel_i_q7[16:0], channel_bit};
            channel_q_q7 <= {channel_q_q7[16:0], channel_i_q7[17]};
        end
    end

    drm_equalizer_q8 equalizer (
        .clk(equalizer_clk), .reset_n(reset_n),
        .received_i(received_i), .received_q(received_q),
        .channel_i_q7(channel_i_q7), .channel_q_q7(channel_q_q7),
        .carrier(9'd123), .in_valid(cell_valid), .in_ready(cell_ready),
        .signal_i_q8(signal_i_q8), .signal_q_q8(signal_q_q8),
        .channel_mag_q8(channel_mag_q8), .out_carrier(out_carrier),
        .out_valid(result_valid), .out_ready(result_ready),
        .zero_channel(zero_channel));

    assign result_data = ^signal_i_q8 ^ ^signal_q_q8 ^
                         ^channel_mag_q8 ^ ^out_carrier;
endmodule
