// One-byte elastic boundary used to qualify the FPGA -> MCU frame transport.
// The future DRM RTL replaces the producer side of this block; the ready/valid
// contract and captured DOFM byte stream remain unchanged.
module drm_frame_ingress (
    input  logic       clk,
    input  logic       reset_n,
    input  logic       in_valid,
    output logic       in_ready,
    input  logic [7:0] in_data,
    output logic       out_valid,
    input  logic       out_ready,
    output logic [7:0] out_data
);
    logic       full;
    logic [7:0] data_q;

    assign in_ready = !full || out_ready;
    assign out_valid = full;
    assign out_data = data_q;

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            full   <= 1'b0;
            data_q <= 8'h00;
        end else if (in_ready) begin
            full <= in_valid;
            if (in_valid)
                data_q <= in_data;
        end
    end
endmodule
