/* FPGA-master SPI-mode-0 transport for complete equalized DRM symbols.
 *
 * Transaction, MSB first while CS is low:
 *   0..3   "DEQ1"
 *   4      protocol version (1)
 *   5      robustness mode
 *   6      spectrum occupancy
 *   7      flags (bit 0: fixed Q8.8 payload)
 *   8..11  sequence, big endian
 *   12..13 cell count, big endian
 *   14..15 signed symbol ID, sign extended, big endian
 *   16..   cells: signed I Q8.8, signed Q Q8.8, unsigned |H| Q8.8
 *   final  CRC-16/CCITT-FALSE over header and cells, big endian
 *
 * A symbol is buffered before CS falls, making the transaction compatible
 * with ESP-IDF SPI-slave DMA (known length, no clock gaps in a byte).  Small
 * inter-byte gaps permit synchronous M9K reads and are legal SPI timing.
 */
module drm_equalized_spi_tx #(
    parameter integer DIVIDER = 4,
    parameter integer CELL_BYTES = 6,
    parameter logic [7:0] MAGIC_BYTE_1 = 8'h45,
    parameter logic [7:0] MAGIC_BYTE_2 = 8'h51,
    parameter logic [7:0] MAGIC_BYTE_3 = 8'h31,
    parameter logic [7:0] FORMAT_FLAGS = 8'h01
) (
    input  logic               clk,
    input  logic               reset_n,
    input  logic               frame_valid,
    output logic               frame_ready,
    input  logic        [31:0] frame_sequence,
    input  logic        [8:0]  frame_cell_count,
    input  logic        [1:0]  frame_robustness_mode,
    input  logic        [2:0]  frame_spectrum_occupancy,
    input  logic signed [7:0]  frame_symbol_id,
    input  logic signed [15:0] cell_i_q8,
    input  logic signed [15:0] cell_q_q8,
    input  logic        [15:0] cell_channel_q8,
    input  logic               cell_valid,
    output logic               cell_ready,
    output logic               spi_clk,
    output logic               spi_data,
    output logic               spi_cs_n,
    output logic               frame_done,
    output logic               format_error
);
    localparam integer HALF_DIVIDER = DIVIDER / 2;
    localparam logic [7:0] HALF_COUNT = 8'(HALF_DIVIDER - 1);
    localparam logic [7:0] FULL_COUNT = 8'(DIVIDER - 1);

    logic [47:0] cell_mem [0:511];
    logic [8:0] cell_waddr, cell_raddr;
    logic [47:0] cell_rdata;
    logic [31:0] sequence_reg;
    logic [8:0] cell_count_reg;
    logic [1:0] mode_reg;
    logic [2:0] occupancy_reg;
    logic signed [7:0] symbol_reg;

    typedef enum logic [2:0] {
        ST_IDLE, ST_LOAD, ST_WAIT_RAM, ST_PREP, ST_BITS, ST_DONE
    } state_t;
    typedef enum logic [1:0] {PH_HEADER, PH_PAYLOAD, PH_CRC_HI, PH_CRC_LO} phase_t;
    state_t state;
    phase_t phase;
    logic [4:0] header_index;
    logic [2:0] payload_byte;
    logic [7:0] tx_byte;
    logic [2:0] bit_index;
    logic [7:0] divider_count;
    logic [15:0] crc;

    function automatic [15:0] crc16_byte(input logic [15:0] crc_in,
                                          input logic [7:0] data);
        logic [15:0] value;
        begin
            value = crc_in ^ {data, 8'h00};
            for (integer n = 0; n < 8; n = n + 1)
                value = value[15] ? {value[14:0], 1'b0} ^ 16'h1021
                                  : {value[14:0], 1'b0};
            crc16_byte = value;
        end
    endfunction

    function automatic [7:0] header_value(input logic [4:0] index);
        begin
            case (index)
                0: header_value = 8'h44; 1: header_value = MAGIC_BYTE_1;
                2: header_value = MAGIC_BYTE_2; 3: header_value = MAGIC_BYTE_3;
                4: header_value = 8'h01;
                5: header_value = {6'b0, mode_reg};
                6: header_value = {5'b0, occupancy_reg};
                7: header_value = FORMAT_FLAGS;
                8: header_value = sequence_reg[31:24];
                9: header_value = sequence_reg[23:16];
                10: header_value = sequence_reg[15:8];
                11: header_value = sequence_reg[7:0];
                12: header_value = {7'b0, cell_count_reg[8]};
                13: header_value = cell_count_reg[7:0];
                14: header_value = {8{symbol_reg[7]}};
                15: header_value = symbol_reg;
                default: header_value = 0;
            endcase
        end
    endfunction

    function automatic [7:0] payload_value(input logic [2:0] index);
        begin
            case (index)
                0: payload_value = cell_rdata[47:40];
                1: payload_value = cell_rdata[39:32];
                2: payload_value = cell_rdata[31:24];
                3: payload_value = cell_rdata[23:16];
                4: payload_value = cell_rdata[15:8];
                default: payload_value = cell_rdata[7:0];
            endcase
        end
    endfunction

    assign frame_ready = state == ST_IDLE;
    assign cell_ready = state == ST_LOAD && cell_waddr < cell_count_reg;

    always_ff @(posedge clk) begin
        if (cell_valid && cell_ready)
            cell_mem[cell_waddr] <= {cell_i_q8, cell_q_q8, cell_channel_q8};
        cell_rdata <= cell_mem[cell_raddr];
    end

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state <= ST_IDLE; phase <= PH_HEADER;
            cell_waddr <= 0; cell_raddr <= 0;
            sequence_reg <= 0; cell_count_reg <= 0;
            mode_reg <= 0; occupancy_reg <= 0; symbol_reg <= 0;
            header_index <= 0; payload_byte <= 0; tx_byte <= 0;
            bit_index <= 0; divider_count <= 0; crc <= 16'hffff;
            spi_clk <= 0; spi_data <= 0; spi_cs_n <= 1;
            frame_done <= 0; format_error <= 0;
        end else begin
            frame_done <= 0;
            case (state)
                ST_IDLE: begin
                    spi_clk <= 0; spi_data <= 0; spi_cs_n <= 1;
                    divider_count <= 0;
                    if (frame_valid && frame_ready) begin
                        sequence_reg <= frame_sequence;
                        cell_count_reg <= frame_cell_count;
                        mode_reg <= frame_robustness_mode;
                        occupancy_reg <= frame_spectrum_occupancy;
                        symbol_reg <= frame_symbol_id;
                        cell_waddr <= 0;
                        format_error <= frame_cell_count == 0;
                        state <= ST_LOAD;
                    end
                end
                ST_LOAD: if (cell_valid && cell_ready) begin
                    cell_waddr <= cell_waddr + 1'b1;
                    if (cell_waddr + 1'b1 == cell_count_reg) begin
                        cell_raddr <= 0;
                        header_index <= 0;
                        payload_byte <= 0;
                        phase <= PH_HEADER;
                        crc <= 16'hffff;
                        state <= ST_WAIT_RAM;
                    end
                end
                ST_WAIT_RAM: state <= ST_PREP;
                ST_PREP: begin
                    case (phase)
                        PH_HEADER: tx_byte <= header_value(header_index);
                        PH_PAYLOAD: tx_byte <= payload_value(payload_byte);
                        PH_CRC_HI: tx_byte <= crc[15:8];
                        default: tx_byte <= crc[7:0];
                    endcase
                    case (phase)
                        PH_HEADER: spi_data <= |(header_value(header_index) & 8'h80);
                        PH_PAYLOAD: spi_data <= |(payload_value(payload_byte) & 8'h80);
                        PH_CRC_HI: spi_data <= crc[15];
                        default: spi_data <= crc[7];
                    endcase
                    bit_index <= 7;
                    divider_count <= 0;
                    spi_cs_n <= 0;
                    state <= ST_BITS;
                end
                ST_BITS: begin
                    if (divider_count == HALF_COUNT) begin
                        divider_count <= divider_count + 1'b1;
                        spi_clk <= 1;
                    end else if (divider_count == FULL_COUNT) begin
                        divider_count <= 0;
                        spi_clk <= 0;
                        if (bit_index != 0) begin
                            bit_index <= bit_index - 1'b1;
                            spi_data <= tx_byte[bit_index - 1'b1];
                        end else begin
                            if (phase == PH_HEADER || phase == PH_PAYLOAD)
                                crc <= crc16_byte(crc, tx_byte);
                            case (phase)
                                PH_HEADER: begin
                                    if (header_index == 15) begin
                                        phase <= PH_PAYLOAD;
                                        payload_byte <= 0;
                                    end else
                                        header_index <= header_index + 1'b1;
                                    state <= ST_PREP;
                                end
                                PH_PAYLOAD: begin
                                    if (payload_byte == CELL_BYTES-1) begin
                                        payload_byte <= 0;
                                        if (cell_raddr + 1'b1 == cell_count_reg) begin
                                            phase <= PH_CRC_HI;
                                            state <= ST_PREP;
                                        end else begin
                                            cell_raddr <= cell_raddr + 1'b1;
                                            state <= ST_WAIT_RAM;
                                        end
                                    end else begin
                                        payload_byte <= payload_byte + 1'b1;
                                        state <= ST_PREP;
                                    end
                                end
                                PH_CRC_HI: begin phase <= PH_CRC_LO; state <= ST_PREP; end
                                default: state <= ST_DONE;
                            endcase
                        end
                    end else
                        divider_count <= divider_count + 1'b1;
                end
                ST_DONE: begin
                    spi_clk <= 0; spi_data <= 0; spi_cs_n <= 1;
                    frame_done <= 1;
                    state <= ST_IDLE;
                end
                default: state <= ST_IDLE;
            endcase
        end
    end
endmodule
