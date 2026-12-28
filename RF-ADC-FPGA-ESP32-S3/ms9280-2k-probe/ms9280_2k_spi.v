// Compact source-synchronous SPI output probe. The MCU is the SPI slave.
// One five-byte mode-0 frame per complex output. Wire format is MSB-first:
// overrange flag, seven-bit sequence, signed I high/low, signed Q high/low.
module ms9280_2k_spi(
    input wire clk,
    input wire rst,
    input wire [9:0] adc_data,
    input wire adc_otr,
    output reg spi_ncs,
    output reg spi_sck,
    output wire spi_data
);
    wire [15:0] i_out, q_out;
    wire out_valid, out_otr;
    ms9280_2k_probe ddc(
        .clk(clk), .rst(rst), .adc_data(adc_data), .adc_otr(adc_otr),
        .i_out(i_out), .q_out(q_out), .out_valid(out_valid), .out_otr(out_otr)
    );

    reg [39:0] shifter;
    reg [6:0] packet_sequence;
    reg [5:0] bits_left;
    reg half_period;
    assign spi_data = shifter[39];

    always @(posedge clk) begin
        if (rst) begin
            spi_ncs <= 1;
            spi_sck <= 0;
            shifter <= 0;
            packet_sequence <= 0;
            bits_left <= 0;
            half_period <= 0;
        end else if (spi_ncs) begin
            if (out_valid) begin
                shifter <= {out_otr, packet_sequence, i_out, q_out};
                packet_sequence <= packet_sequence + 1'b1;
                bits_left <= 40;
                half_period <= 0;
                spi_ncs <= 0;
            end
        end else begin
            half_period <= ~half_period;
            if (half_period) begin
                if (!spi_sck) begin
                    spi_sck <= 1;
                end else begin
                    spi_sck <= 0;
                    bits_left <= bits_left - 1'b1;
                    shifter <= {shifter[38:0], 1'b0};
                    if (bits_left == 1)
                        spi_ncs <= 1;
                end
            end
        end
    end
endmodule
