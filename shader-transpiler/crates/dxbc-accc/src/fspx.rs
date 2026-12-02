//! Synthetic `FSPX` section table carried inside an `ACCC` chunk payload.
//!
//! This is BetterXen's clean-room layout for synthetic blobs and for inputs
//! that adopt the same layout. It is not a description of a console compiler's
//! on-disk format. A successful parse does not mean the bytes are RDNA 2
//! machine code from any particular GPU, and it is not Xbox hardware
//! verification. Section 6 is a byte range only; this module does not
//! disassemble it.
//!
//! Version-1 entries are 12 or 16 bytes. The 12-byte form stays because this
//! repository's own synthetic fixtures use it: the tests in this crate and
//! `tests/conformance/test_shader_gate`. The 16-byte form `{id, offset, size, 0}`
//! is used only when every entry's fourth word is 0 and the first section's
//! offset equals `16 + count * 16`, so the first section begins where the
//! header and the table end. Any other table keeps the 12-byte parse. For
//! 16-byte tables, section 1 is treated as opaque (its bounds are validated and
//! recorded in `sections`, while `stage_config` stays `None` and the stage
//! remains unknown) rather than requiring the 12-byte synthetic stage layout.
//! An offset inside the header plus the table of the stride in use is a layout
//! mismatch, including a 16-byte table whose first section starts inside
//! `16 + count * 16`.
//!
//! A version-1 table holds at most [`FSPX_MAX_SECTIONS`] descriptors. A larger
//! count is rejected before any descriptor is compared with another, so
//! inspection stays allocation-free and the pairwise check stays bounded.
//!
//! A descriptor whose offset lands inside the 16-byte header or the
//! descriptor table itself is a layout mismatch, reported apart from a
//! section that runs past the end of the payload. Read through this layout,
//! such a table is not merely truncated or corrupt: its descriptors do not
//! mean `(id, offset, size)` relative to the payload as this module assumes.
//! It is still an error, and the container is still refused.

use super::{ShaderStage, read_u32_le};

/// Most sections one synthetic FSPX table may declare.
///
/// Validation re-reads earlier descriptors from the payload and does not
/// allocate. At this cap the pairwise check is at most 2,016 comparisons.
/// `65` or more is an error before that loop starts.
pub const FSPX_MAX_SECTIONS: usize = 64;

/// One bounds-checked section descriptor.
///
/// `offset` is relative to the first byte of the `FSPX` payload (the `FSPX`
/// magic), not relative to the enclosing DXBC container.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct FspxSection {
    pub id: u32,
    pub offset: u32,
    pub size: u32,
}

/// Section 1, the shader stage configuration.
///
/// `stage` uses the `bx_shader_stage_t` numbering from
/// `abi/include/bx_shader_bridge.h`: 0 unknown, 1 pixel, 2 vertex, 3 geometry,
/// 4 hull, 5 domain, 6 compute, 7 library, 8 mesh, 9 amplification.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct FspxStageConfig {
    pub offset: u32,
    pub size: u32,
    pub stage: ShaderStage,
    pub shader_model_major: u8,
    pub shader_model_minor: u8,
}

/// Section 6, the RDNA 2 code byte range inside the `FSPX` payload.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct FspxCodeBounds {
    pub offset: u32,
    pub size: u32,
}

/// A parsed synthetic `FSPX` table.
///
/// Version 0 is the magic-only stub: `section_count` must be 0 and no section
/// bytes are read. Version 1 is the section table.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct FspxInfo {
    pub version: u32,
    pub flags: u32,
    pub sections: Vec<FspxSection>,
    pub section0: Option<FspxSection>,
    pub stage_config: Option<FspxStageConfig>,
    pub rdna_code: Option<FspxCodeBounds>,
    pub section7: Option<FspxSection>,
}

impl FspxInfo {
    /// Return the section 6 bytes, or `None` when the recorded bounds do not
    /// fit in `fspx_payload`.
    pub fn rdna_code_bytes<'a>(&self, fspx_payload: &'a [u8]) -> Option<&'a [u8]> {
        let code = self.rdna_code.as_ref()?;
        let start = code.offset as usize;
        let end = start.checked_add(code.size as usize)?;
        fspx_payload.get(start..end)
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum FspxError {
    Truncated,
    BadVersion(u32),
    SectionOutOfBounds {
        section_id: u32,
    },
    /// The descriptor's offset lies inside the header plus descriptor table,
    /// the region this layout reserves, so the table does not follow it.
    LayoutMismatch {
        section_id: u32,
        offset: u32,
        table_end: u32,
    },
    DuplicateSection {
        section_id: u32,
    },
    Overlap {
        section_id: u32,
    },
    BadStageConfig,
    TooManySections(u32),
}

const HEADER_LEN: usize = 16;
/// 12-byte `{id, offset, size}`.
///
/// Kept because this repository's own synthetic fixtures use it: the tests
/// in this crate and `tests/conformance/test_shader_gate`.
const DESCRIPTOR_LEN: usize = 12;
/// 16-byte `{id, offset, size, 0}`. Selected when every fourth word is 0 and
/// the first section begins at `16 + count * 16`. Otherwise [`DESCRIPTOR_LEN`].
const WIDE_DESCRIPTOR_LEN: usize = 16;
const STAGE_CONFIG_LEN: usize = 12;

fn stage_from_abi(raw: u32) -> Option<ShaderStage> {
    Some(match raw {
        0 => ShaderStage::Unknown,
        1 => ShaderStage::Pixel,
        2 => ShaderStage::Vertex,
        3 => ShaderStage::Geometry,
        4 => ShaderStage::Hull,
        5 => ShaderStage::Domain,
        6 => ShaderStage::Compute,
        7 => ShaderStage::Library,
        8 => ShaderStage::Mesh,
        9 => ShaderStage::Amplification,
        _ => return None,
    })
}

fn section_end(offset: u32, size: u32, table_end: usize, payload_len: usize) -> Option<usize> {
    let start = usize::try_from(offset).ok()?;
    let len = usize::try_from(size).ok()?;
    let end = start.checked_add(len)?;
    if start < table_end || end > payload_len {
        return None;
    }
    Some(end)
}

fn ranges_overlap(a_off: u32, a_size: u32, b_off: u32, b_size: u32) -> bool {
    let a0 = u64::from(a_off);
    let a1 = a0 + u64::from(a_size);
    let b0 = u64::from(b_off);
    let b1 = b0 + u64::from(b_size);
    a0 < b1 && b0 < a1
}

fn stage_from_body(body: &[u8]) -> Result<(ShaderStage, u8, u8), FspxError> {
    if body.len() != STAGE_CONFIG_LEN {
        return Err(FspxError::BadStageConfig);
    }
    let stage_raw = read_u32_le(body, 0).ok_or(FspxError::BadStageConfig)?;
    let major = read_u32_le(body, 4).ok_or(FspxError::BadStageConfig)?;
    let minor = read_u32_le(body, 8).ok_or(FspxError::BadStageConfig)?;
    let stage = stage_from_abi(stage_raw).ok_or(FspxError::BadStageConfig)?;
    let shader_model_major = u8::try_from(major).map_err(|_| FspxError::BadStageConfig)?;
    let shader_model_minor = u8::try_from(minor).map_err(|_| FspxError::BadStageConfig)?;
    Ok((stage, shader_model_major, shader_model_minor))
}

fn descriptor_at(
    payload: &[u8],
    index: usize,
    stride: usize,
) -> Result<(u32, u32, u32), FspxError> {
    let at = HEADER_LEN
        .checked_add(index.checked_mul(stride).ok_or(FspxError::Truncated)?)
        .ok_or(FspxError::Truncated)?;
    let id = read_u32_le(payload, at).ok_or(FspxError::Truncated)?;
    let offset = read_u32_le(payload, at + 4).ok_or(FspxError::Truncated)?;
    let size = read_u32_le(payload, at + 8).ok_or(FspxError::Truncated)?;
    Ok((id, offset, size))
}

/// 16-byte when the table itself says so; otherwise the 12-byte fixture stride.
///
/// Every entry's fourth `u32` must be 0, and the first section's offset must
/// equal `16 + count * 16`. A table that fails either check keeps today's
/// 12-byte parse, which still rejects an offset inside its own header and
/// table. A 16-byte stride whose first section does start on that boundary
/// still rejects a later entry that points inside it.
fn descriptor_stride(payload: &[u8], count: usize) -> usize {
    let Some(wide_end) = count
        .checked_mul(WIDE_DESCRIPTOR_LEN)
        .and_then(|bytes| HEADER_LEN.checked_add(bytes))
    else {
        return DESCRIPTOR_LEN;
    };
    if count == 0 || wide_end > payload.len() {
        return DESCRIPTOR_LEN;
    }
    let Ok(wide_end_u32) = u32::try_from(wide_end) else {
        return DESCRIPTOR_LEN;
    };
    for index in 0..count {
        let Some(pad_at) = index
            .checked_mul(WIDE_DESCRIPTOR_LEN)
            .and_then(|bytes| HEADER_LEN.checked_add(bytes))
            .and_then(|start| start.checked_add(12))
        else {
            return DESCRIPTOR_LEN;
        };
        if read_u32_le(payload, pad_at) != Some(0) {
            return DESCRIPTOR_LEN;
        }
    }
    match read_u32_le(payload, HEADER_LEN + 4) {
        Some(offset) if offset == wide_end_u32 => WIDE_DESCRIPTOR_LEN,
        _ => DESCRIPTOR_LEN,
    }
}

struct FspxHeader {
    version: u32,
    flags: u32,
    count: usize,
    stride: usize,
    table_end: usize,
}

/// `Ok(None)` when the payload does not start with `FSPX`.
fn read_fspx_header(payload: &[u8]) -> Result<Option<FspxHeader>, FspxError> {
    if payload.get(..4) != Some(b"FSPX".as_slice()) {
        return Ok(None);
    }
    if payload.len() < HEADER_LEN {
        return Err(FspxError::Truncated);
    }
    let version = read_u32_le(payload, 4).ok_or(FspxError::Truncated)?;
    let section_count = read_u32_le(payload, 8).ok_or(FspxError::Truncated)?;
    let flags = read_u32_le(payload, 12).ok_or(FspxError::Truncated)?;
    if version == 0 {
        if section_count != 0 {
            return Err(FspxError::BadVersion(0));
        }
        return Ok(Some(FspxHeader {
            version,
            flags,
            count: 0,
            stride: DESCRIPTOR_LEN,
            table_end: HEADER_LEN,
        }));
    }
    if version != 1 {
        return Err(FspxError::BadVersion(version));
    }
    let count = usize::try_from(section_count).map_err(|_| FspxError::Truncated)?;
    if count > FSPX_MAX_SECTIONS {
        return Err(FspxError::TooManySections(section_count));
    }
    let stride = descriptor_stride(payload, count);
    let table_bytes = count.checked_mul(stride).ok_or(FspxError::Truncated)?;
    let table_end = HEADER_LEN
        .checked_add(table_bytes)
        .ok_or(FspxError::Truncated)?;
    if table_end > payload.len() {
        return Err(FspxError::Truncated);
    }
    Ok(Some(FspxHeader {
        version,
        flags,
        count,
        stride,
        table_end,
    }))
}

/// Validate every descriptor by re-reading earlier ones from `payload`.
///
/// The check does not allocate. `on_section` receives the section bytes.
fn walk_sections(
    payload: &[u8],
    header: &FspxHeader,
    mut on_section: impl FnMut(FspxSection, &[u8]) -> Result<(), FspxError>,
) -> Result<(), FspxError> {
    for index in 0..header.count {
        let (id, offset, size) = descriptor_at(payload, index, header.stride)?;
        if usize::try_from(offset).is_ok_and(|start| start < header.table_end) {
            // `table_end` is at most 16 + 64 * 16 bytes, so it fits in u32.
            let table_end = u32::try_from(header.table_end).unwrap_or(u32::MAX);
            return Err(FspxError::LayoutMismatch {
                section_id: id,
                offset,
                table_end,
            });
        }
        let end = section_end(offset, size, header.table_end, payload.len())
            .ok_or(FspxError::SectionOutOfBounds { section_id: id })?;
        for prev in 0..index {
            let (prev_id, prev_off, prev_size) = descriptor_at(payload, prev, header.stride)?;
            if prev_id == id {
                return Err(FspxError::DuplicateSection { section_id: id });
            }
            if ranges_overlap(prev_off, prev_size, offset, size) {
                return Err(FspxError::Overlap { section_id: id });
            }
        }
        let start = usize::try_from(offset)
            .map_err(|_| FspxError::SectionOutOfBounds { section_id: id })?;
        let body = payload
            .get(start..end)
            .ok_or(FspxError::SectionOutOfBounds { section_id: id })?;
        on_section(FspxSection { id, offset, size }, body)?;
    }
    Ok(())
}

/// Stage word from a version-1 table, without retaining the section list.
///
/// `Ok(None)` means the payload is not `FSPX`. `Ok(Some(scan))` is a
/// magic-only stub or a valid table. `scan.stage` is set only when section 1
/// is present.
pub(crate) struct FspxStageScan {
    pub stage: Option<(ShaderStage, u8, u8)>,
}

pub(crate) fn scan_fspx(payload: &[u8]) -> Result<Option<FspxStageScan>, FspxError> {
    let Some(header) = read_fspx_header(payload)? else {
        return Ok(None);
    };
    let mut stage = None;
    walk_sections(payload, &header, |section, body| {
        if section.id == 1 && header.stride == DESCRIPTOR_LEN {
            stage = Some(stage_from_body(body)?);
        }
        Ok(())
    })?;
    Ok(Some(FspxStageScan { stage }))
}

/// Parse an `ACCC` payload.
///
/// `Ok(None)` means the payload does not start with `FSPX`. `Ok(Some(_))` is a
/// magic-only stub or a complete section table. Malformed `FSPX` bytes are
/// `Err` and never panic.
pub(crate) fn parse_fspx(payload: &[u8]) -> Result<Option<FspxInfo>, FspxError> {
    let Some(header) = read_fspx_header(payload)? else {
        return Ok(None);
    };
    let mut sections = Vec::new();
    let mut section0 = None;
    let mut stage_config = None;
    let mut rdna_code = None;
    let mut section7 = None;
    walk_sections(payload, &header, |section, body| {
        match section.id {
            0 => section0 = Some(section),
            1 if header.stride == DESCRIPTOR_LEN => {
                let (stage, shader_model_major, shader_model_minor) = stage_from_body(body)?;
                stage_config = Some(FspxStageConfig {
                    offset: section.offset,
                    size: section.size,
                    stage,
                    shader_model_major,
                    shader_model_minor,
                });
            }
            6 => {
                rdna_code = Some(FspxCodeBounds {
                    offset: section.offset,
                    size: section.size,
                });
            }
            7 => section7 = Some(section),
            _ => {}
        }
        sections.push(section);
        Ok(())
    })?;
    Ok(Some(FspxInfo {
        version: header.version,
        flags: header.flags,
        sections,
        section0,
        stage_config,
        rdna_code,
        section7,
    }))
}
