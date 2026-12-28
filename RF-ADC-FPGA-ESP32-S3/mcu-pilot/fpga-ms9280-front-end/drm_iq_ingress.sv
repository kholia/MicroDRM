/*
 * Simulation/production boundary for the DRM algorithm core.
 *
 * The checked-in Airspy fixture is signed complex 8-bit IQ. The real MS9280
 * frontend will connect its 24 ksps result at the 16-bit side of this module;
 * Verilator uses the CS8 side to replay the same receiver input deterministically.
 */
module drm_iq_ingress (
    input  wire               clk,
    input  wire               reset_n,
    input  wire signed [7:0]  input_i,
    input  wire signed [7:0]  input_q,
    input  wire               input_valid,
    output wire               input_ready,
    output reg signed [15:0]  output_i,
    output reg signed [15:0]  output_q,
    output reg                output_valid,
    input  wire               output_ready
);
    /* One-entry elastic buffer. A stalled sample and valid remain stable. */
    assign input_ready = !output_valid || output_ready;

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            output_i <= 0;
            output_q <= 0;
            output_valid <= 0;
        end else if (input_ready) begin
            output_valid <= input_valid;
            if (input_valid) begin
                /* This is the same signed 8-to-16 conversion used by SoX for
                   the established host oracle: preserve the byte as the MSB. */
                output_i <= {input_i, 8'b0};
                output_q <= {input_q, 8'b0};
            end
        end
    end
endmodule
