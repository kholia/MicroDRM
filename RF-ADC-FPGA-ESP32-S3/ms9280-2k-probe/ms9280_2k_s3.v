// The FPGA is the mode-0 SPI host. The S3 toggles spi_ready for every
// armed DMA descriptor. A frame contains 32 complex samples and an 8-byte
// header. ADC capture continues even if both SPI buffers are full.
module ms9280_2k_s3 (
    input wire clk,
    input wire rst,
    input wire [9:0] adc_data,
    input wire adc_otr,
    input wire spi_ready,
    output reg spi_ncs,
    output reg spi_sck,
    output wire spi_data
);
    reg [1:0] reset_pipe;
    always @(posedge clk or posedge rst)
        if (rst)
            reset_pipe <= 2'b11;
        else
            reset_pipe <= {reset_pipe[0], 1'b0};
    wire reset = reset_pipe[1];

    wire [15:0] i_sample, q_sample;
    wire sample_valid, sample_otr;
    ms9280_2k_probe ddc (
        .clk(clk), .rst(reset), .adc_data(adc_data), .adc_otr(adc_otr),
        .i_out(i_sample), .q_out(q_sample), .out_valid(sample_valid),
        .out_otr(sample_otr)
    );

    reg [31:0] storage [0:63];
    reg [31:0] sample_word;
    reg [31:0] bank_sequence [0:1];
    reg [1:0] bank_otr;
    reg [1:0] full;
    reg write_bank, read_bank;
    reg [4:0] pair_index;
    reg capture_block, block_otr;
    reg [31:0] sequence_number;

    reg ready_meta, ready_sync, ready_used;
    reg half_period;
    reg [31:0] shifter;
    reg [5:0] word_index;
    reg [4:0] bit_index;

    // While transmitting word 1 (sequence), prefetch sample 0. During
    // payload words, prefetch the following sample while the SPI word shifts.
    wire [4:0] prefetch_index = word_index[4:0] - 5'd1;
    wire store_sample = pair_index == 0 ? !full[write_bank] : capture_block;
    always @(posedge clk) begin
        if (!reset && sample_valid && store_sample)
            storage[{write_bank, pair_index}] <= {i_sample, q_sample};
        sample_word <= storage[{read_bank, prefetch_index}];
    end

    assign spi_data = shifter[31];
    always @(posedge clk) begin
        if (reset) begin
            full <= 0;
            bank_otr <= 0;
            write_bank <= 0;
            read_bank <= 0;
            pair_index <= 0;
            capture_block <= 0;
            block_otr <= 0;
            sequence_number <= 0;
            ready_meta <= 0;
            ready_sync <= 0;
            ready_used <= 0;
            spi_ncs <= 1;
            spi_sck <= 0;
            half_period <= 0;
            shifter <= 0;
            word_index <= 0;
            bit_index <= 0;
        end else begin
            ready_meta <= spi_ready;
            ready_sync <= ready_meta;
            if (sample_valid) begin
                pair_index <= pair_index + 1'b1;
                if (pair_index == 0) begin
                    capture_block <= !full[write_bank];
                    block_otr <= sample_otr;
                end else begin
                    block_otr <= block_otr | sample_otr;
                end
                if (pair_index == 31) begin
                    sequence_number <= sequence_number + 1'b1;
                    if (capture_block) begin
                        bank_sequence[write_bank] <= sequence_number;
                        bank_otr[write_bank] <= block_otr | sample_otr;
                        full[write_bank] <= 1'b1;
                        write_bank <= ~write_bank;
                    end
                end
            end

            if (spi_ncs) begin
                if (full[read_bank] && ready_sync != ready_used) begin
                    ready_used <= ready_sync;
                    spi_ncs <= 0;
                    half_period <= 0;
                    word_index <= 0;
                    bit_index <= 31;
                    shifter <= {16'h4951, 8'd32, 7'd0, bank_otr[read_bank]};
                end
            end else begin
                half_period <= ~half_period;
                if (half_period) begin
                    spi_sck <= ~spi_sck;
                    if (spi_sck) begin
                        if (bit_index != 0) begin
                            bit_index <= bit_index - 1'b1;
                            shifter <= {shifter[30:0], 1'b0};
                        end else if (word_index == 33) begin
                            spi_ncs <= 1;
                            full[read_bank] <= 0;
                            read_bank <= ~read_bank;
                        end else begin
                            bit_index <= 31;
                            word_index <= word_index + 1'b1;
                            shifter <= word_index == 0 ? bank_sequence[read_bank]
                                                       : sample_word;
                        end
                    end
                end
            end
        end
    end
endmodule
