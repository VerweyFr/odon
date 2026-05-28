//! JPEG 2000 bytes-to-bytes codec for zarrs, via libopenjp2 C wrapper.
//!
//! Decodes chunks with codec id `"imagecodecs_jpeg2k"` (written by Python
//! zarr-jpeg2k / Glencoe Software or by the ome_zarr_testdata generator).

use std::any::Any;
use std::borrow::Cow;
use std::sync::Arc;

use zarrs_codec::{
    ArrayBytesRaw, BytesRepresentation, BytesToBytesCodecTraits, Codec, CodecError,
    CodecMetadataOptions, CodecOptions, CodecRuntimePluginV2, CodecRuntimeRegistryHandleV2,
    CodecTraits, PartialDecoderCapability, PartialEncoderCapability, RecommendedConcurrency,
};
// Re-exported from zarrs to avoid extra direct dependencies.
use zarrs::metadata::Configuration;
use zarrs::plugin::{ExtensionName, ZarrVersion};

// ─── FFI (links against openjp2_wrapper.c compiled in build.rs) ─────────────

mod ffi {
    use std::os::raw::{c_int, c_uchar};

    unsafe extern "C" {
        /// Decode J2K codestream → uint16 pixel data (little-endian in memory).
        /// `out_data` must be pre-allocated with `out_count` u16 elements.
        /// Returns 0 on success.
        pub fn j2k_decode(
            input: *const c_uchar,
            input_size: usize,
            out_data: *mut u16,
            out_count: usize,
        ) -> c_int;
    }
}

// ─── Codec struct ────────────────────────────────────────────────────────────

#[derive(Debug, Clone)]
pub struct Jpeg2000Codec;

// ─── ExtensionName ───────────────────────────────────────────────────────────

impl ExtensionName for Jpeg2000Codec {
    fn name(&self, _version: ZarrVersion) -> Option<Cow<'static, str>> {
        Some(Cow::Borrowed("imagecodecs_jpeg2k"))
    }
}

// ─── CodecTraits ─────────────────────────────────────────────────────────────

impl CodecTraits for Jpeg2000Codec {
    fn as_any(&self) -> &dyn Any {
        self
    }

    fn configuration(&self, _version: ZarrVersion, _options: &CodecMetadataOptions) -> Option<Configuration> {
        // No configuration to serialize; this is a read-only runtime codec.
        None
    }

    fn partial_decoder_capability(&self) -> PartialDecoderCapability {
        PartialDecoderCapability {
            partial_read: false,
            partial_decode: false,
        }
    }

    fn partial_encoder_capability(&self) -> PartialEncoderCapability {
        PartialEncoderCapability {
            partial_encode: false,
        }
    }
}

// ─── BytesToBytesCodecTraits ─────────────────────────────────────────────────

impl BytesToBytesCodecTraits for Jpeg2000Codec {
    fn into_dyn(self: Arc<Self>) -> Arc<dyn BytesToBytesCodecTraits> {
        self as Arc<dyn BytesToBytesCodecTraits>
    }

    fn recommended_concurrency(
        &self,
        _decoded_representation: &BytesRepresentation,
    ) -> Result<RecommendedConcurrency, CodecError> {
        Ok(RecommendedConcurrency::new_maximum(1))
    }

    fn encoded_representation(&self, _decoded_representation: &BytesRepresentation) -> BytesRepresentation {
        BytesRepresentation::UnboundedSize
    }

    fn encode<'a>(
        &self,
        _decoded_value: ArrayBytesRaw<'a>,
        _options: &CodecOptions,
    ) -> Result<ArrayBytesRaw<'a>, CodecError> {
        Err(CodecError::Other(
            "imagecodecs_jpeg2k: encode not supported (odon is read-only)".to_string(),
        ))
    }

    fn decode<'a>(
        &self,
        encoded_value: ArrayBytesRaw<'a>,
        decoded_representation: &BytesRepresentation,
        _options: &CodecOptions,
    ) -> Result<ArrayBytesRaw<'a>, CodecError> {
        // Number of decoded bytes → number of uint16 pixels.
        let out_bytes = decoded_representation
            .size()
            .ok_or_else(|| {
                CodecError::Other(
                    "imagecodecs_jpeg2k: cannot decode without known output size".to_string(),
                )
            })? as usize;
        let out_count = out_bytes / 2; // each u16 pixel = 2 bytes

        let mut pixels = vec![0u16; out_count];
        let ret = unsafe {
            ffi::j2k_decode(
                encoded_value.as_ptr(),
                encoded_value.len(),
                pixels.as_mut_ptr(),
                out_count,
            )
        };
        if ret != 0 {
            return Err(CodecError::Other(format!(
                "imagecodecs_jpeg2k: j2k_decode failed (code {ret})"
            )));
        }

        // Reinterpret u16 pixels as little-endian bytes (zarrs stores data LE).
        let bytes: Vec<u8> = pixels
            .iter()
            .flat_map(|&v| v.to_le_bytes())
            .collect();
        Ok(Cow::Owned(bytes))
    }
}

// ─── Registration ─────────────────────────────────────────────────────────────

/// Register the JPEG 2000 codec with zarrs' runtime V2 codec registry.
///
/// Returns a handle; the plugin remains registered for the lifetime of the program
/// regardless, since the registry holds its own Arc.
pub fn register_jpeg2000_codec() -> CodecRuntimeRegistryHandleV2 {
    zarrs_codec::register_codec_v2(CodecRuntimePluginV2::new(
        |name| name == "imagecodecs_jpeg2k",
        |_metadata| Ok(Codec::BytesToBytes(Arc::new(Jpeg2000Codec))),
    ))
}
