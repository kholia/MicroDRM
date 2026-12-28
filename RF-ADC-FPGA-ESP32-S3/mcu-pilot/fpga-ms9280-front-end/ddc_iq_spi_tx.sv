/* FPGA-master, SPI-mode-0 transport for 24 ksps complex IQ.
 *
 * Each active-low-CS transaction is 80 bits, MSB first:
 *   sync[15:0]=0xd24c, sequence[7:0], flags[7:0], I[15:0], Q[15:0], CRC16.
 * CRC-16/CCITT-FALSE covers the first 64 bits.  At a 30.72 MHz fabric clock,
 * DIVIDER=4 produces a 7.68 MHz SPI clock and a 10.42 us transaction, leaving
 * over 31 us of idle time before the next 24 ksps sample.
 */
module ddc_iq_spi_tx #(
    parameter integer DIVIDER = 4
) (
    input  logic               clk,
    input  logic               reset_n,
    input  logic signed [15:0] iq_i,
    input  logic signed [15:0] iq_q,
    input  logic        [7:0]  flags,
    input  logic               iq_valid,
    output logic               iq_ready,
    output logic               spi_clk,
    output logic               spi_data,
    output logic               spi_cs_n
);
    localparam integer HALF_DIVIDER = DIVIDER / 2;
    localparam logic [7:0] HALF_DIVIDER_COUNT = 8'(HALF_DIVIDER - 1);
    localparam logic [7:0] FULL_DIVIDER_COUNT = 8'(DIVIDER - 1);
    logic [78:0] shift_register;
    logic [7:0] sequence_counter;
    logic [6:0] bit_index;
    logic [7:0] divider_count;
    logic       active;

    function automatic [15:0] crc16_ccitt(input logic [63:0] payload);
        logic [15:0] crc;
        begin
            crc = 16'hffff;
            for (integer b = 63; b >= 0; b = b - 1) begin
                if (crc[15] ^ payload[b])
                    crc = {crc[14:0], 1'b0} ^ 16'h1021;
                else
                    crc = {crc[14:0], 1'b0};
            end
            crc16_ccitt = crc;
        end
    endfunction

    logic [63:0] pending_payload;
    always_comb pending_payload = {16'hd24c, sequence_counter, flags, iq_i, iq_q};
    assign iq_ready = !active;

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            shift_register <= 0; sequence_counter <= 0; bit_index <= 0;
            divider_count <= 0; active <= 0;
            spi_clk <= 0; spi_data <= 0; spi_cs_n <= 1;
        end else begin
            if (!active) begin
                spi_clk <= 0; spi_cs_n <= 1; divider_count <= 0;
                if (iq_valid) begin
                    shift_register <= {pending_payload[62:0],
                                       crc16_ccitt(pending_payload)};
                    spi_data <= pending_payload[63];
                    bit_index <= 7'd79;
                    spi_cs_n <= 0;
                    active <= 1;
                    sequence_counter <= sequence_counter + 1'b1;
                end
            end else if (divider_count == HALF_DIVIDER_COUNT) begin
                divider_count <= divider_count + 1'b1;
                spi_clk <= 1;
            end else if (divider_count == FULL_DIVIDER_COUNT) begin
                divider_count <= 0;
                spi_clk <= 0;
                if (bit_index == 0) begin
                    active <= 0;
                    spi_cs_n <= 1;
                    spi_data <= 0;
                end else begin
                    shift_register <= {shift_register[77:0], 1'b0};
                    spi_data <= shift_register[78];
                    bit_index <= bit_index - 1'b1;
                end
            end else begin
                divider_count <= divider_count + 1'b1;
            end
        end
    end
endmodule
