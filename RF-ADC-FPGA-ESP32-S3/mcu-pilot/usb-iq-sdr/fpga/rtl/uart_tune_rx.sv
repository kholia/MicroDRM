/* CRC-protected 1-Mbaud one-wire tuning receiver.
 *
 * Frame, least-significant tuning-word byte first:
 *   A5 5A 01 sequence phase[7:0] phase[15:8] phase[23:16] phase[31:24] CRC8
 * CRC-8/ATM uses polynomial 0x07, initial value zero, over command through
 * phase[31:24].  A new NCO word is exposed only after a valid complete frame.
 */
module uart_tune_rx #(
    parameter integer CLOCK_HZ = 30000000,
    parameter integer BAUD = 1000000,
    parameter [31:0] DEFAULT_PHASE_INCREMENT = 32'd113387137
) (
    input  wire        clk,
    input  wire        reset_n,
    input  wire        uart_rx,
    output reg  [31:0] phase_increment,
    output reg         tune_valid,
    output reg         crc_error
);
    localparam integer CLOCKS_PER_BIT = CLOCK_HZ / BAUD;
    localparam integer HALF_BIT = CLOCKS_PER_BIT / 2;
    localparam integer CLOCK_COUNT_WIDTH = $clog2(CLOCKS_PER_BIT);

    localparam [1:0] UART_IDLE = 0, UART_START = 1,
                     UART_DATA = 2, UART_STOP = 3;
    reg rx_meta;
    reg rx_sync;
    reg [1:0] uart_state;
    reg [CLOCK_COUNT_WIDTH-1:0] clock_count;
    reg [2:0] bit_index;
    reg [7:0] received_byte;
    reg byte_valid;

    /* The input is asynchronous to the 30 MHz sample clock. */
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            rx_meta <= 1'b1;
            rx_sync <= 1'b1;
        end else begin
            rx_meta <= uart_rx;
            rx_sync <= rx_meta;
        end
    end

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            uart_state <= UART_IDLE;
            clock_count <= 0;
            bit_index <= 0;
            received_byte <= 0;
            byte_valid <= 0;
        end else begin
            byte_valid <= 0;
            case (uart_state)
                UART_IDLE: begin
                    clock_count <= 0;
                    bit_index <= 0;
                    if (!rx_sync) uart_state <= UART_START;
                end
                UART_START: begin
                    if (clock_count == CLOCK_COUNT_WIDTH'(HALF_BIT-1)) begin
                        clock_count <= 0;
                        if (!rx_sync) uart_state <= UART_DATA;
                        else uart_state <= UART_IDLE;
                    end else clock_count <= clock_count + 1'b1;
                end
                UART_DATA: begin
                    if (clock_count == CLOCK_COUNT_WIDTH'(CLOCKS_PER_BIT-1)) begin
                        clock_count <= 0;
                        received_byte[bit_index] <= rx_sync;
                        if (bit_index == 3'd7) begin
                            bit_index <= 0;
                            uart_state <= UART_STOP;
                        end else bit_index <= bit_index + 1'b1;
                    end else clock_count <= clock_count + 1'b1;
                end
                UART_STOP: begin
                    if (clock_count == CLOCK_COUNT_WIDTH'(CLOCKS_PER_BIT-1)) begin
                        clock_count <= 0;
                        uart_state <= UART_IDLE;
                        if (rx_sync) byte_valid <= 1;
                    end else clock_count <= clock_count + 1'b1;
                end
                default: uart_state <= UART_IDLE;
            endcase
        end
    end

    function automatic [7:0] crc8_atm;
        input [7:0] crc_in;
        input [7:0] data;
        integer i;
        reg [7:0] crc;
        begin
            crc = crc_in;
            for (i = 7; i >= 0; i = i - 1) begin
                if (crc[7] ^ data[i]) crc = {crc[6:0], 1'b0} ^ 8'h07;
                else crc = {crc[6:0], 1'b0};
            end
            crc8_atm = crc;
        end
    endfunction

    reg [3:0] frame_state;
    reg [31:0] pending_phase;
    reg [7:0] frame_crc;
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            frame_state <= 4'd0;
            pending_phase <= 0;
            frame_crc <= 0;
            phase_increment <= DEFAULT_PHASE_INCREMENT;
            tune_valid <= 0;
            crc_error <= 0;
        end else begin
            tune_valid <= 0;
            crc_error <= 0;
            if (byte_valid) begin
                case (frame_state)
                    0: if (received_byte == 8'hA5) frame_state <= 4'd1;
                    1: begin
                        if (received_byte == 8'h5A) frame_state <= 4'd2;
                        else frame_state <= received_byte == 8'hA5 ? 4'd1 : 4'd0;
                    end
                    2: begin
                        if (received_byte == 8'h01) begin
                            frame_crc <= crc8_atm(0, received_byte);
                            frame_state <= 4'd3;
                        end else frame_state <= 4'd0;
                    end
                    3: begin
                        /* Sequence is protected by CRC but otherwise opaque. */
                        frame_crc <= crc8_atm(frame_crc, received_byte);
                        frame_state <= 4'd4;
                    end
                    4, 5, 6, 7: begin
                        pending_phase[8*(frame_state-4) +: 8] <= received_byte;
                        frame_crc <= crc8_atm(frame_crc, received_byte);
                        frame_state <= frame_state + 1'b1;
                    end
                    8: begin
                        frame_state <= 4'd0;
                        if (received_byte == frame_crc) begin
                            phase_increment <= pending_phase;
                            tune_valid <= 1;
                        end else crc_error <= 1;
                    end
                    default: frame_state <= 4'd0;
                endcase
            end
        end
    end

    initial begin
        if (CLOCKS_PER_BIT < 8)
            $error("uart_tune_rx requires at least eight clocks per bit");
        if ((CLOCK_HZ % BAUD) != 0)
            $error("uart_tune_rx requires an integer clocks-per-bit ratio");
    end
endmodule
