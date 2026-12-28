/*
 * Continuous-symbol adapter for drm_fft576_q15.
 *
 * The 24 ksps frontend deposits one useful 576-sample Mode-A symbol every
 * 24 ms while the serialized FFT consumes a completed symbol in a short
 * burst.  Two capture banks decouple those rates: one bank may fill while
 * the other is copied into the FFT's in-place working RAM.
 */
module drm_fft576_pingpong (
    input  logic               clk,
    input  logic               reset_n,
    input  logic signed [15:0] in_i,
    input  logic signed [15:0] in_q,
    input  logic               in_valid,
    output logic               in_ready,
    output logic signed [15:0] out_i,
    output logic signed [15:0] out_q,
    output logic        [9:0]  out_bin,
    output logic               out_valid,
    input  logic               out_ready,
    output logic               frame_done,
    output logic        [1:0]  buffered_frames
);
    logic signed [31:0] capture_mem [0:1151];
    logic        [10:0] capture_waddr;
    logic        [10:0] capture_raddr;
    logic signed [31:0] capture_wdata;
    logic signed [31:0] capture_rdata;
    logic               capture_we;
    logic [1:0] bank_full;
    logic       write_bank;
    logic [9:0] write_address;
    logic       write_target;

    logic       read_bank;
    logic [9:0] read_address;
    logic signed [31:0] feed_data;
    logic       feed_valid;
    logic       fft_in_ready;
    typedef enum logic [1:0] {
        FEED_IDLE, FEED_ISSUE, FEED_LATCH, FEED_VALID
    } feed_state_t;
    feed_state_t feed_state;

    always_comb begin
        /* Prefer the expected alternating bank, but recover if only the
         * other bank is available (for example immediately after reset). */
        if (!bank_full[write_bank])
            write_target = write_bank;
        else
            write_target = ~write_bank;
        in_ready = !bank_full[write_target];
        buffered_frames = bank_full;
        capture_we = in_valid && in_ready;
        capture_wdata = {in_i, in_q};
        capture_waddr = (write_target ? 11'd576 : 11'd0) + write_address;
        capture_raddr = (read_bank ? 11'd576 : 11'd0) + read_address;
    end

    /* A canonical simple-dual-port template keeps both symbol banks in M9Ks.
     * Read latency is deliberately absorbed by the small feed state machine. */
    always_ff @(posedge clk) begin
        if (capture_we)
            capture_mem[capture_waddr] <= capture_wdata;
        capture_rdata <= capture_mem[capture_raddr];
    end

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            bank_full <= 2'b00;
            write_bank <= 1'b0;
            write_address <= 10'd0;
            read_bank <= 1'b0;
            read_address <= 10'd0;
            feed_data <= 32'sd0;
            feed_valid <= 1'b0;
            feed_state <= FEED_IDLE;
        end else begin
            if (in_valid && in_ready) begin
                if (write_address == 10'd575) begin
                    bank_full[write_target] <= 1'b1;
                    write_address <= 10'd0;
                    write_bank <= ~write_target;
                end else begin
                    write_address <= write_address + 1'b1;
                    write_bank <= write_target;
                end
            end

            case (feed_state)
                FEED_IDLE: begin
                    feed_valid <= 1'b0;
                    if (fft_in_ready && bank_full[read_bank]) begin
                        read_address <= 10'd0;
                        feed_state <= FEED_ISSUE;
                    end
                end
                FEED_ISSUE: feed_state <= FEED_LATCH;
                FEED_LATCH: begin
                    feed_data <= capture_rdata;
                    feed_valid <= 1'b1;
                    feed_state <= FEED_VALID;
                end
                FEED_VALID: begin
                    if (feed_valid && fft_in_ready) begin
                        feed_valid <= 1'b0;
                        if (read_address == 10'd575) begin
                            bank_full[read_bank] <= 1'b0;
                            read_bank <= ~read_bank;
                            read_address <= 10'd0;
                            feed_state <= FEED_IDLE;
                        end else begin
                            read_address <= read_address + 1'b1;
                            feed_state <= FEED_ISSUE;
                        end
                    end
                end
                default: feed_state <= FEED_IDLE;
            endcase
        end
    end

    drm_fft576_q15 fft (
        .clk(clk), .reset_n(reset_n),
        .in_i(feed_data[31:16]), .in_q(feed_data[15:0]),
        .in_valid(feed_valid), .in_ready(fft_in_ready),
        .out_i(out_i), .out_q(out_q), .out_bin(out_bin),
        .out_valid(out_valid), .out_ready(out_ready),
        .busy(), .frame_done(frame_done));
endmodule
