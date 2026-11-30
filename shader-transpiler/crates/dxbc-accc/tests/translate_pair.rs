//! `bx_shader_translate_pair` through its C entry point.
//!
//! The expected HLSL and layout are the Python prototype's output for the same pair (the golden
//! files of `gfx10-translate`); the expected keys are computed here from the FNV authors'
//! published parameters, not by the bridge.

use dxbc_accc::{
    BX_SHADER_ERR_INVALID_BLOB, BX_SHADER_ERR_UNSUPPORTED, BX_SHADER_OK, BxShaderPairTranslation,
    bx_shader_free_pair_translation, bx_shader_translate_pair,
};

const VS_HEX: &str = include_str!("../../gfx10-translate/tests/goldens/textured.vs.hex");
const PS_HEX: &str = include_str!("../../gfx10-translate/tests/goldens/textured.ps.hex");
const VS_HLSL: &str = include_str!("../../gfx10-translate/tests/goldens/textured.vs.hlsl");
const PS_HLSL: &str = include_str!("../../gfx10-translate/tests/goldens/textured.ps.hlsl");
const LAYOUT: &str = include_str!("../../gfx10-translate/tests/goldens/textured.il");

/// Instruction words as the little-endian bytes of a raw code blob.
fn code(hex: &str) -> Vec<u8> {
    hex.split_whitespace()
        .flat_map(|w| u32::from_str_radix(w, 16).unwrap().to_le_bytes())
        .collect()
}

fn fnv1a64(data: &[u8]) -> u64 {
    let mut h: u64 = 14_695_981_039_346_656_037;
    for b in data {
        h = (h ^ u64::from(*b)).wrapping_mul(1_099_511_628_211);
    }
    h
}

fn text(ptr: *const u8, len: usize) -> String {
    if ptr.is_null() {
        return String::new();
    }
    // SAFETY: the bridge returned `len` bytes at `ptr`.
    String::from_utf8(unsafe { std::slice::from_raw_parts(ptr, len) }.to_vec()).unwrap()
}

fn translate(vs: &[u8], ps: &[u8]) -> (i32, BxShaderPairTranslation) {
    let mut out = std::mem::MaybeUninit::<BxShaderPairTranslation>::uninit();
    // SAFETY: both inputs are readable slices and `out` is writable.
    let status = unsafe {
        bx_shader_translate_pair(
            vs.as_ptr(),
            vs.len(),
            ps.as_ptr(),
            ps.len(),
            out.as_mut_ptr(),
        )
    };
    // SAFETY: the bridge fills `out` in every case.
    (status, unsafe { out.assume_init() })
}

#[test]
fn a_pair_translates_to_the_prototypes_output() {
    let (vs, ps) = (code(VS_HEX), code(PS_HEX));
    let (status, mut t) = translate(&vs, &ps);
    assert_eq!(status, BX_SHADER_OK);
    assert_eq!(text(t.vs_hlsl, t.vs_hlsl_len), VS_HLSL);
    assert_eq!(text(t.ps_hlsl, t.ps_hlsl_len), PS_HLSL);
    assert_eq!(text(t.layout, t.layout_len), LAYOUT);
    assert!(t.reason.is_null() && t.reason_len == 0);
    assert_eq!((t.vs_key, t.ps_key), (fnv1a64(&vs), fnv1a64(&ps)));
    // SAFETY: `t` was filled by the bridge and is freed once.
    unsafe { bx_shader_free_pair_translation(&mut t) };
    assert!(t.vs_hlsl.is_null() && t.ps_hlsl.is_null() && t.layout.is_null());
    assert_eq!(
        (t.vs_hlsl_len, t.ps_hlsl_len, t.layout_len, t.vs_key),
        (0, 0, 0, 0)
    );
    // Freeing a cleared structure, or none, does nothing.
    unsafe { bx_shader_free_pair_translation(&mut t) };
    unsafe { bx_shader_free_pair_translation(std::ptr::null_mut()) };
}

#[test]
fn a_refusal_carries_its_reason_and_the_keys() {
    // image_store v0, v[1:2], s[20:27] dmask:0x1 dim:2D ; s_endpgm (llvm-mc, gfx1030): the
    // translator has no rule for image stores.
    let (vs, ps) = (code(VS_HEX), code("f0200108 00050001 bf810000"));
    let (status, mut t) = translate(&vs, &ps);
    assert_eq!(status, BX_SHADER_ERR_UNSUPPORTED);
    let reason = text(t.reason, t.reason_len);
    assert!(reason.contains("image_store"), "{reason}");
    assert!(t.vs_hlsl.is_null() && t.ps_hlsl.is_null() && t.layout.is_null());
    assert_eq!((t.vs_key, t.ps_key), (fnv1a64(&vs), fnv1a64(&ps)));
    // SAFETY: as above.
    unsafe { bx_shader_free_pair_translation(&mut t) };
    assert!(t.reason.is_null());
}

#[test]
fn unreadable_inputs_are_invalid() {
    let (vs, ps) = (code(VS_HEX), code(PS_HEX));
    // An empty stage.
    let (status, t) = translate(&vs, &[]);
    assert_eq!(status, BX_SHADER_ERR_INVALID_BLOB);
    assert!(t.vs_hlsl.is_null() && t.reason.is_null());
    // A container (DXBC magic) that holds no console code.
    let mut not_code = b"DXBC".to_vec();
    not_code.extend([0u8; 60]);
    let (status, t) = translate(&not_code, &ps);
    assert_eq!(status, BX_SHADER_ERR_INVALID_BLOB);
    assert!(t.vs_hlsl.is_null() && t.reason.is_null());
    // No output structure, and NULL inputs with a length.
    // SAFETY: a null `out` is not written; null inputs are not read.
    unsafe {
        assert_eq!(
            bx_shader_translate_pair(
                vs.as_ptr(),
                vs.len(),
                ps.as_ptr(),
                ps.len(),
                std::ptr::null_mut()
            ),
            BX_SHADER_ERR_INVALID_BLOB
        );
        let mut out = std::mem::MaybeUninit::<BxShaderPairTranslation>::uninit();
        assert_eq!(
            bx_shader_translate_pair(
                std::ptr::null(),
                16,
                ps.as_ptr(),
                ps.len(),
                out.as_mut_ptr()
            ),
            BX_SHADER_ERR_INVALID_BLOB
        );
    }
}
