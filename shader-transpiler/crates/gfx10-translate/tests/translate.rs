//! The translator against its reference. The golden files hold small VS/PS pairs written in
//! GFX10.3 assembly, assembled by the public LLVM assembler, with the HLSL and input layout the
//! Python prototype (scripts/console-shader/translate.py) produces for them; regenerate them
//! with scripts/console-shader/gen_translate_goldens.py. Between them the cases use every rule
//! the translator has. Refusals are checked separately.

use gfx10_translate::decode::decode;
use gfx10_translate::translate::{Stage, Translator, translate_pair};

fn words(hex: &str) -> Vec<u32> {
    hex.split_whitespace()
        .map(|w| u32::from_str_radix(w, 16).unwrap())
        .collect()
}

fn golden(case: &str, vs: &str, ps: &str, vs_hlsl: &str, ps_hlsl: &str, il: &str) {
    let vs = decode(&words(vs)).unwrap_or_else(|e| panic!("{case} VS: {e}"));
    let ps = decode(&words(ps)).unwrap_or_else(|e| panic!("{case} PS: {e}"));
    let t = translate_pair(&vs, &ps).unwrap_or_else(|e| panic!("{case}: {e}"));
    assert_eq!(t.vs_hlsl, vs_hlsl, "{case} VS HLSL");
    assert_eq!(t.ps_hlsl, ps_hlsl, "{case} PS HLSL");
    assert_eq!(t.layout, il, "{case} layout");
}

macro_rules! golden_case {
    ($test:ident, $name:literal) => {
        #[test]
        fn $test() {
            golden(
                $name,
                include_str!(concat!("goldens/", $name, ".vs.hex")),
                include_str!(concat!("goldens/", $name, ".ps.hex")),
                include_str!(concat!("goldens/", $name, ".vs.hlsl")),
                include_str!(concat!("goldens/", $name, ".ps.hlsl")),
                include_str!(concat!("goldens/", $name, ".il")),
            );
        }
    };
}

golden_case!(textured_pair_matches_the_prototype, "textured");
golden_case!(alu_families_match_the_prototype, "alu");
golden_case!(vertex_buffers_match_the_prototype, "buffers");

/// Translates one stage given as instruction words, returning the refusal if any.
fn refusal(stage: Stage, hex: &str) -> Option<String> {
    let insts = decode(&words(hex)).unwrap();
    Translator::new(stage).run(&insts).err().map(|e| e.0)
}

// Encodings from llvm-mc (gfx1030); each program ends in s_endpgm (bf810000).
#[test]
fn refuses_what_it_does_not_model() {
    // v_add_nc_u32_e64 v0, v1, v2 clamp: saturating integer arithmetic is refused, not dropped
    // (float clamp and omod are translated; see vop3_float_modifiers).
    assert!(
        refusal(Stage::Pixel, "d5258000 02020501 bf810000")
            .unwrap()
            .starts_with("modifier in")
    );
    // s_load_dwordx8 s[8:15], s[4:5], 0x20: a texture from a descriptor table the model does not
    // know. (A 4-dword load from such a table is a sampler and is accepted.)
    assert!(
        refusal(Stage::Pixel, "f40c0202 fa000020 bf810000")
            .unwrap()
            .starts_with("descriptor load from")
    );
    assert_eq!(refusal(Stage::Pixel, "f4080002 fa000010 bf810000"), None);
    // s_swappc_b64 s[4:5], s[4:5] in a pixel shader.
    assert!(refusal(Stage::Pixel, "be842104 bf810000").is_some());
}

#[test]
fn a_pixel_shader_reading_an_attribute_the_vertex_shader_does_not_export_is_refused() {
    // VS: s_swappc_b64 s[4:5], s[4:5]; exp pos0, v4, v5, v6, v7 done; s_endpgm
    // PS: v_interp_mov_f32_e32 v2, p0, attr1.x; exp mrt0, v2, off, off, off done; s_endpgm
    let vs = decode(&words("be842104 f80008cf 07060504 bf810000")).unwrap();
    let ps = decode(&words("c80a0402 f8000801 00000002 bf810000")).unwrap();
    let err = translate_pair(&vs, &ps).unwrap_err();
    assert_eq!(err.0, "PS reads attr1 that the VS does not export");
}

#[test]
fn s_movk_sign_extends() {
    // s_movk_i32 s0, 0xffff; v_mov_b32_e32 v0, s0; exp mrt0, v0, off, off, off done; s_endpgm
    let insts = decode(&words("b000ffff 7e000200 f8000801 00000000 bf810000")).unwrap();
    let mut t = Translator::new(Stage::Pixel);
    t.run(&insts).unwrap();
    let (vs, params) = gfx10_translate::translate::build_vs(&{
        let mut v = Translator::new(Stage::Vertex);
        v.run(&decode(&words("be842104 f80008cf 07060504 bf810000")).unwrap())
            .unwrap();
        v
    })
    .unwrap();
    let ps = gfx10_translate::translate::build_ps(&t, &params).unwrap();
    assert!(vs.contains("o.pos"));
    assert!(ps.contains("s0 = 4294967295u;"), "{ps}");
}

/// The multiply-add family (not in the prototype). Encodings from llvm-mc (v_mac/v_mad/v_madak/
/// v_madmk for gfx1010, v_fmaak/v_fmamk for gfx1030); the expected HLSL follows the ISA's
/// definitions (D = S0*S1 + D; S0*S1 + S2; S0*S1 + K; S0*K + S1), written out here.
#[test]
fn multiply_add_family() {
    let cases = [
        (
            "3e000501",
            "v0 = asuint(mad(asfloat(v1), asfloat(v2), asfloat(v0)));",
        ),
        (
            "d51f0000 22020501",
            "v0 = asuint(mad(asfloat((asuint(-asfloat(v1)))), asfloat(v2), asfloat(v0)));",
        ),
        (
            "d5410000 040e0501",
            "v0 = asuint(mad(asfloat(v1), asfloat(v2), asfloat(v3)));",
        ),
        (
            "42000501 3f800000",
            "v0 = asuint(mad(asfloat(v1), asfloat(v2), asfloat(0x3f800000u)));",
        ),
        (
            "40000501 40000000",
            "v0 = asuint(mad(asfloat(v1), asfloat(0x40000000u), asfloat(v2)));",
        ),
        (
            "5a000501 3f800000",
            "v0 = asuint(mad(asfloat(v1), asfloat(v2), asfloat(0x3f800000u)));",
        ),
        (
            "58000501 40000000",
            "v0 = asuint(mad(asfloat(v1), asfloat(0x40000000u), asfloat(v2)));",
        ),
    ];
    // VS: s_swappc_b64 s[4:5], s[4:5]; exp pos0, v4, v5, v6, v7 done; s_endpgm
    let vs = decode(&words("be842104 f80008cf 07060504 bf810000")).unwrap();
    for (hex, line) in cases {
        // PS: <instruction>; exp mrt0, v0, off, off, off done; s_endpgm
        let ps = decode(&words(&format!("{hex} f8000801 00000000 bf810000"))).unwrap();
        let t = translate_pair(&vs, &ps).unwrap_or_else(|e| panic!("{hex}: {e}"));
        assert!(
            t.ps_hlsl.contains(&format!("    {line}\n")),
            "{hex}:\n{}",
            t.ps_hlsl
        );
    }
}

/// Extensions beyond the prototype: 32-lane execution-mask bookkeeping has no HLSL counterpart
/// (as the 64-lane form), and a compressed export with its second half disabled exports zeros
/// there. Encodings from llvm-mc (gfx1030, wave32).
#[test]
fn wave32_mask_bookkeeping_and_half_compressed_exports() {
    let vs = decode(&words("be842104 f80008cf 07060504 bf810000")).unwrap();
    // s_mov_b32 s94, exec_lo; s_wqm_b32 exec_lo, exec_lo; v_mov_b32_e32 v0, s2;
    // s_and_b32 exec_lo, exec_lo, s94; exp mrt0, v0, v0, off, off done compr vm; s_endpgm
    let ps = decode(&words(
        "bede037e befe097e 7e000202 877e5e7e f8001c03 00000000 bf810000",
    ))
    .unwrap();
    let t = translate_pair(&vs, &ps).unwrap_or_else(|e| panic!("{e}"));
    assert!(t.ps_hlsl.contains("    v0 = s2;\n"), "{}", t.ps_hlsl);
    assert!(
        t.ps_hlsl.contains(
            "float4 exp0_mrt0 = float4(f16tof32(v0 & 0xffffu), f16tof32(v0 >> 16), 0.0f, 0.0f);"
        ),
        "{}",
        t.ps_hlsl
    );
    assert!(
        !t.ps_hlsl.contains("s94 ="),
        "the mask copy must not be emitted:\n{}",
        t.ps_hlsl
    );
}

/// VOP3 modifiers (#719): input abs then neg on float sources, omod then clamp on a float
/// result; clamp on an integer instruction (saturating arithmetic) stays refused. Encodings from
/// llvm-mc (gfx1030).
#[test]
fn vop3_float_modifiers() {
    let vs = decode(&words("be842104 f80008cf 07060504 bf810000")).unwrap();
    let hlsl = |inst: &str| {
        let ps = decode(&words(&format!("{inst} f8000801 00000000 bf810000"))).unwrap();
        translate_pair(&vs, &ps).map(|t| t.ps_hlsl)
    };

    // v_max_f32_e64 v0, v1, v2 clamp
    let t = hlsl("d5108000 02020501").unwrap();
    assert!(
        t.contains("    v0 = asuint(saturate(max(asfloat(v1), asfloat(v2))));\n"),
        "{t}"
    );
    // v_mul_f32_e64 v0, v1, v2 mul:2
    let t = hlsl("d5080000 0a020501").unwrap();
    assert!(
        t.contains("    v0 = asuint((asfloat(v1) * asfloat(v2)) * 2.0f);\n"),
        "{t}"
    );
    // v_add_f32_e64 v0, |v1|, -|v2|: abs first, then neg.
    let t = hlsl("d5030300 42020501").unwrap();
    assert!(t.contains("asfloat((asuint(abs(asfloat(v1)))))"), "{t}");
    assert!(
        t.contains("asfloat((asuint(-asfloat((asuint(abs(asfloat(v2))))))))"),
        "{t}"
    );
    // v_mul_legacy_f32_e64 v0, |v1|, |v2|
    let t = hlsl("d5070300 02020501").unwrap();
    assert!(
        t.contains("abs(asfloat(v1))") && t.contains("abs(asfloat(v2))"),
        "{t}"
    );
    // v_add_nc_u32_e64 v0, v1, v2 clamp: integer saturation is a different operation.
    let err = hlsl("d5258000 02020501").unwrap_err();
    assert!(err.0.starts_with("modifier in"), "{err}");
}

/// Integer, conversion and lane instructions (#716). Encodings from llvm-mc (gfx1030); each
/// expected line follows the instruction's ISA definition.
#[test]
fn integer_conversion_and_lane_instructions() {
    // (instruction words, register moved to v0 before the export, expected line)
    let cases: &[(&str, &str, &str)] = &[
        ("81000201", "7e000200", "s0 = (s1 + s2);"),
        (
            "8300c201",
            "7e000200",
            "s0 = (uint)min((int)s1, (int)4294967294u);",
        ),
        (
            "7e000f01",
            "",
            "v0 = (isnan(asfloat(v1)) ? 0u : (asfloat(v1) >= 4294967296.0f ? 0xffffffffu : (uint)max(asfloat(v1), 0.0f)));",
        ),
        ("7e002301", "", "v0 = asuint((float)(v1 & 0xffu));"),
        ("7e002701", "", "v0 = asuint((float)((v1 >> 16) & 0xffu));"),
        ("7e005701", "", "v0 = asuint((1.0f / asfloat(v1)));"),
        ("d7460000 04090501", "", "v0 = ((v1 << (2u & 31u)) + v2);"),
        (
            "d5480000 02111101",
            "",
            "v0 = (((4u & 31u) == 0u) ? 0u : ((8u & 31u) + (4u & 31u) >= 32u ? (v1 >> (8u & 31u)) : ((v1 >> (8u & 31u)) & ((1u << (4u & 31u)) - 1u))));",
        ),
        ("d54a0000 040e0501", "", "v0 = ((v1 & v2) | (~v1 & v3));"),
        ("d76d0000 000e0501", "", "v0 = (v1 + v2 + s3);"),
        ("7e080501", "7e000204", "s4 = WaveReadLaneFirst(v1);"),
    ];
    let vs = decode(&words("be842104 f80008cf 07060504 bf810000")).unwrap();
    for (inst, mov, line) in cases {
        // PS: <instruction>; [v_mov_b32_e32 v0, sN]; exp mrt0, v0, off, off, off done; s_endpgm
        let ps = decode(&words(&format!("{inst} {mov} f8000801 00000000 bf810000"))).unwrap();
        let t = translate_pair(&vs, &ps).unwrap_or_else(|e| panic!("{inst}: {e}"));
        assert!(
            t.ps_hlsl.contains(&format!("    {line}\n")),
            "{inst}:\n{}",
            t.ps_hlsl
        );
    }
}

/// Descriptor tables of further root parameters (#715): s9 is root parameter 1's table pointer,
/// read through `s_mov_b32 s10, s9; s_mov_b32 s11, 0`. Its entry 2 (byte 0x40, 32-byte entries)
/// is a constant buffer in register space 101; a constant-buffer load with a register offset is
/// an indexed read. Encodings from llvm-mc (gfx1030).
#[test]
fn root_parameter_tables_and_register_offsets() {
    let vs = decode(&words("be842104 f80008cf 07060504 bf810000")).unwrap();
    // s_mov_b32 s10, s9; s_mov_b32 s11, 0; s_load_dwordx4 s[0:3], s[10:11], 0x40;
    // s_buffer_load_dword s4, s[0:3], 0x8; s_buffer_load_dword s5, s[0:3], s6;
    // v_mov_b32_e32 v0, s4; v_mov_b32_e32 v1, s5; exp mrt0, v0, v1, off, off done; s_endpgm
    let ps = decode(&words(
        "be8a0309 be8b0380 f4080005 fa000040 f4200100 fa000008 f4200140 0c000000 7e000204 7e020205 f8000803 00000100 bf810000",
    ))
    .unwrap();
    let t = translate_pair(&vs, &ps).unwrap_or_else(|e| panic!("{e}"));
    assert!(
        t.ps_hlsl
            .contains("cbuffer CB1_2 : register(b2, space101) { uint4 cb1_2[4096]; };"),
        "{}",
        t.ps_hlsl
    );
    assert!(
        t.ps_hlsl.contains("    s4 = cb1_2_word(2);\n"),
        "{}",
        t.ps_hlsl
    );
    assert!(
        t.ps_hlsl.contains("    s5 = cb1_2_word((s6 >> 2) + 0u);\n"),
        "{}",
        t.ps_hlsl
    );
    assert_eq!(t.layout, "FETCH 1\nUSE CB 1 2\n");
}

/// image_load and image_gather4_lz (#718): integer-coordinate loads from 2D and 3D textures
/// (declared by the dimension they are read with) and a green-channel gather. Textures come from
/// root table 0 entries 1 and 2. Encodings from llvm-mc (gfx1030).
#[test]
fn image_loads_and_gathers() {
    let vs = decode(&words("be842104 f80008cf 07060504 bf810000")).unwrap();
    // s_load_dwordx8 s[20:27], s[8:9], 0x20; s_load_dwordx8 s[28:35], s[8:9], 0x40;
    // image_load v[0:3], v[4:5], s[20:27] dmask:0xf dim:2D; image_load v6, v[4:6], s[28:35] dmask:0x1 dim:3D;
    // image_gather4_lz v[8:11], v[4:5], s[20:27], s[36:39] dmask:0x2 dim:2D;
    // exp mrt0, v0, v6, v8, v11 done; s_endpgm
    let ps = decode(&words(
        "f40c0504 fa000020 f40c0704 fa000040 f0000f08 00050004 f0000110 00070604 f11c0208 01250804 f800080f 0b080600 bf810000",
    ))
    .unwrap();
    let t = translate_pair(&vs, &ps).unwrap_or_else(|e| panic!("{e}"));
    let h = &t.ps_hlsl;
    assert!(
        h.contains("Texture2D<float4> tex1 : register(t1, space100);"),
        "{h}"
    );
    assert!(
        h.contains("Texture3D<float4> tex2 : register(t2, space100);"),
        "{h}"
    );
    assert!(
        h.contains("{ float4 r = tex1.Load(int3(asint(v4), asint(v5), 0));"),
        "{h}"
    );
    assert!(
        h.contains("{ float4 r = tex2.Load(int4(asint(v4), asint(v5), asint(v6), 0));"),
        "{h}"
    );
    assert!(
        h.contains("{ float4 r = tex1.GatherGreen(smp0, float2(asfloat(v4), asfloat(v5)));"),
        "{h}"
    );
    assert!(h.contains("  v11 = asuint(r.w);"), "{h}");
    assert_eq!(t.layout, "FETCH 1\nUSE TEX 1\nUSE TEX 2\n");
}

/// image_sample_lz on a 3D texture (#718). MIMG `dim` 2 is SQ_RSRC_IMG_3D; a 3D sample reads
/// three address registers, the normalized coordinates s, t and r, and `_lz` samples mip level 0
/// (RDNA 2 ISA, MIMG). In HLSL that is `Texture3D.SampleLevel(sampler, float3, 0)`. A 2D sample of
/// another texture in the same shader keeps its form. Textures come from root table 0 entries 1
/// and 2. Encodings from llvm-mc (gfx1030).
#[test]
fn image_samples_on_3d_textures() {
    let vs = decode(&words("be842104 f80008cf 07060504 bf810000")).unwrap();
    // s_load_dwordx8 s[20:27], s[8:9], 0x20; s_load_dwordx8 s[28:35], s[8:9], 0x40;
    // image_sample_lz v[0:2], v[4:6], s[28:35], s[36:39] dmask:0x7 dim:SQ_RSRC_IMG_3D;
    // image_sample v3, v[4:5], s[20:27], s[36:39] dmask:0x1 dim:SQ_RSRC_IMG_2D;
    // exp mrt0, v0, v1, v2, v3 done; s_endpgm
    let ps = decode(&words(
        "f40c0504 fa000020 f40c0704 fa000040 f09c0710 01270004 f0800108 01250304 f800080f 03020100 bf810000",
    ))
    .unwrap();
    let t = translate_pair(&vs, &ps).unwrap_or_else(|e| panic!("{e}"));
    let h = &t.ps_hlsl;
    assert!(
        h.contains("Texture3D<float4> tex2 : register(t2, space100);"),
        "{h}"
    );
    assert!(
        h.contains("Texture2D<float4> tex1 : register(t1, space100);"),
        "{h}"
    );
    assert!(
        h.contains(
            "{ float4 r = tex2.SampleLevel(smp0, float3(asfloat(v4), asfloat(v5), asfloat(v6)), 0);"
        ),
        "{h}"
    );
    assert!(h.contains("  v0 = asuint(r.x);"), "{h}");
    assert!(h.contains("  v2 = asuint(r.z);"), "{h}");
    assert!(
        h.contains("{ float4 r = tex1.Sample(smp0, float2(asfloat(v4), asfloat(v5)));"),
        "{h}"
    );
    assert!(h.contains("  v3 = asuint(r.x);"), "{h}");
    assert_eq!(t.layout, "FETCH 1\nUSE TEX 1\nUSE TEX 2\n");
}

/// Sample forms still outside the model are refused, not translated as 2D: a cube map, and 16-bit
/// (a16) addresses. Encodings from llvm-mc (gfx1030).
#[test]
fn refuses_cube_and_a16_samples() {
    // s_load_dwordx8 s[20:27], s[8:9], 0x20;
    // image_sample_lz v[0:3], v[4:6], s[20:27], s[36:39] dmask:0xf dim:SQ_RSRC_IMG_CUBE; s_endpgm
    assert!(refusal(Stage::Pixel, "f40c0504 fa000020 f09c0f18 01250004 bf810000").is_some());
    // image_sample_lz v[0:2], v[4:5], s[20:27], s[36:39] dmask:0x7 dim:SQ_RSRC_IMG_3D a16
    assert!(refusal(Stage::Pixel, "f40c0504 fa000020 f09c0710 41250004 bf810000").is_some());
}

/// A pixel shader's HLSL from instruction words (no interpolated inputs).
fn pixel_hlsl(hex: &str) -> String {
    let insts = decode(&words(hex)).unwrap();
    let mut t = Translator::new(Stage::Pixel);
    t.run(&insts).unwrap();
    gfx10_translate::translate::build_ps(&t, &[]).unwrap()
}

// Encodings from llvm-mc (gfx1030). Expected lines follow the ISA's definitions, not the
// translator: a compare writes the condition for active lanes only; s_and_saveexec saves exec and
// ANDs it with the source; s_cbranch_execz jumps when no lane is active; the export's vm bit
// marks the lanes that survive.
#[test]
fn divergent_if_runs_under_exec() {
    // v_cmp_lt_f32_e32 vcc_lo, v0, v1        (word 0)
    // s_and_saveexec_b32 s0, vcc_lo          (1)
    // s_cbranch_execz 1                      (2: to word 4)
    // v_mov_b32_e32 v2, 1.0                  (3)
    // s_or_b32 exec_lo, exec_lo, s0          (4)
    // exp mrt0 v2, v2, v2, v2 done vm        (5-6)
    // s_endpgm                               (7)
    let ps = pixel_hlsl("7c020300 be803c6a bf880001 7e0402f2 887e007e f800180f 02020202 bf810000");
    let has = |line: &str| assert!(ps.contains(line), "missing `{line}` in\n{ps}");
    has("vcc = exec && (");
    has("bool old_exec = exec;");
    has("exec = exec && vcc;");
    has("m0 = old_exec;");
    has("blk = (!WaveActiveAnyTrue(exec)) ? 4u : 3u;");
    // The move runs only for active lanes; restoring exec reads the saved mask.
    has("if (exec) {");
    has("exec = exec || m0;");
    has("if (!exec) discard;");
    has("return float4(exp_mrt0.x, exp_mrt0.y, exp_mrt0.z, exp_mrt0.w);");
}

#[test]
fn cmpx_removes_lanes_before_the_final_export() {
    // v_cmpx_gt_f32_e32 0.5, v0 ; exp mrt0 v0, v0, v0, v0 done vm ; s_endpgm
    let ps = pixel_hlsl("7c2800f0 f800180f 00000000 bf810000");
    assert!(
        ps.contains("exec = exec && (asfloat(asuint(0.5f)) > asfloat(v0));"),
        "{ps}"
    );
    assert!(ps.contains("if (!exec) discard;"), "{ps}");
}

#[test]
fn early_exit_keeps_the_code_after_it() {
    // s_cmp_eq_u32 s0, 0                     (word 0)
    // s_cbranch_scc1 3                       (1: to word 5)
    // exp mrt0 v0, v0, v0, v0 done vm        (2-3)
    // s_endpgm                               (4)
    // v_mov_b32_e32 v0, 0                    (5)
    // exp mrt0 v0, v0, v0, v0 done vm        (6-7)
    // s_endpgm                               (8)
    let hex = "bf068000 bf850003 f800180f 00000000 bf810000 7e000280 f800180f 00000000 bf810000";
    assert_eq!(decode(&words(hex)).unwrap().len(), 7);
    let ps = pixel_hlsl(hex);
    assert!(ps.contains("scc = s0 == 0u;"), "{ps}");
    assert!(ps.contains("blk = (scc) ? 5u : 2u;"), "{ps}");
    // Both exits export to the same variable, so the one that ran is returned.
    assert_eq!(
        ps.matches("exp_mrt0 = float4(asfloat(v0)").count(),
        2,
        "{ps}"
    );
    // Each s_endpgm ends the loop, as does the fallback for an unknown block.
    assert_eq!(ps.matches("blk = 0xffffffffu;").count(), 3, "{ps}");
}

#[test]
fn samples_run_for_the_whole_quad() {
    // s_load_dwordx8 s[20:27], s[8:9], 0x20 ; v_cmpx_lt_f32_e32 0, v4 ;
    // image_sample v[0:3], v[4:5], s[20:27], s[36:39] dmask:0xf dim:2D ;
    // exp mrt0 v0, v1, v2, v3 done vm ; s_endpgm
    // A sample's derivatives come from its quad, whatever exec holds, so it is not placed under
    // control flow that depends on exec; only the register writes are.
    let ps = pixel_hlsl("f40c0504 fa000020 7c220880 f0800f08 01250004 f800180f 03020100 bf810000");
    assert!(ps.contains("v0 = exec ? (asuint(r.x)) : v0;"), "{ps}");
    assert!(ps.contains("v3 = exec ? (asuint(r.w)) : v3;"), "{ps}");
    let sample = ps.find(".Sample(").expect("a sample");
    assert!(!ps[..sample].contains("if (exec)"), "{ps}");
}
