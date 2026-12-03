# Lib Jpeg Turbo Core

## Purpose

The Lib Jpeg Turbo Core module is the C interface and internal orchestration layer for JPEG compression, decompression, lossless transformation, and TurboJPEG memory APIs used by MeshAgent. It combines the public object model in `jpeglib.h` with internal pipeline contracts in `jpegint.h`, entropy-codec state, image buffering, color conversion, memory management, and the higher-level TurboJPEG API.

The module is primarily a codec library rather than an application service. Its structures are callback-oriented: a compression or decompression object owns a set of pipeline subobjects, and each subobject exposes operations through function pointers. This allows the codec to select baseline, progressive, arithmetic, scaled, buffered, and platform-optimized implementations without changing the public object layout.

## Scope And Boundaries

The module includes the declarations needed by the core JPEG library and by the command-line sample interfaces represented by `cdjpeg.h`. It also exposes the TurboJPEG API for applications that work with in-memory pixels, planar YUV, or JPEG buffers.

The `cdjpeg` declarations are explicitly application support interfaces. They coordinate `cjpeg` and `djpeg` source and destination modules, progress reporting, standard streams, and format-specific I/O; they are not part of the low-level JPEG codec itself.

The module does not define MeshAgent session management, remote desktop transport, or KVM behavior. Those consumers can use the codec as a reusable image-compression component, while platform-specific capture and transport code remains outside this module.

## Architecture Overview

A JPEG operation is assembled around one of two master records:

- `jpeg_compress_struct` describes source pixels, compression parameters, quantization and Huffman tables, scan state, and compression subobjects.
- `jpeg_decompress_struct` describes the JPEG stream, output parameters, marker and scan state, quantization and Huffman tables, and decompression subobjects.
- `jpeg_common_struct` supplies shared error, memory, progress, client-data, and lifecycle state.

```mermaid
flowchart LR
    App["Application or MeshAgent Image Consumer"] --> API["Public JPEG or TurboJPEG API"]
    API --> CInfo["Compression Master Record"]
    API --> DInfo["Decompression Master Record"]
    CInfo --> CStage["Color Convert, Downsample, DCT, Entropy, Marker Write"]
    DInfo --> DStage["Marker Read, Entropy, IDCT, Upsample, Color Convert"]
    CStage --> Memory["Memory Manager and Virtual Arrays"]
    DStage --> Memory
    CStage --> JPEG["JPEG Byte Stream"]
    JPEG --> DStage
    API --> Transform["DCT Coefficient Transform"]
    Transform --> JPEG
```

## Compression Pipeline

Compression begins with a `jpeg_compress_struct` configured by the application. The master controller chooses the pass strategy and initializes the subordinate modules declared in `jpegint.h`.

1. The main controller accepts source rows or raw downsampled data.
2. The preparation controller groups rows and coordinates color conversion and downsampling.
3. The color converter maps input pixels into the JPEG color space.
4. The downsampler reduces chroma resolution according to component sampling factors.
5. The forward DCT converts sample blocks into frequency coefficients and applies quantization.
6. The coefficient controller groups blocks into MCUs and manages full-image buffering when required.
7. The entropy encoder emits Huffman or arithmetic-coded data.
8. The marker writer emits headers, scan markers, optional application markers, restart markers, and the file trailer.

```mermaid
flowchart TD
    CStart["jpeg_start_compress"] --> Source["Input Scanlines or Raw Samples"]
    Source --> Convert["Color Converter"]
    Convert --> Downsample["Downsampler"]
    Downsample --> ForwardDct["Forward DCT and Quantization"]
    ForwardDct --> Coeff["Coefficient Controller"]
    Coeff --> Entropy["Huffman or Arithmetic Encoder"]
    Entropy --> Markers["Marker Writer"]
    Markers --> Output["Compressed JPEG Stream"]
```

The `c_derived_tbl` structure is the encoder-side expanded representation of a Huffman table. It stores the code and code length for every symbol so the hot entropy-encoding path does not repeatedly reconstruct table information.

## Decompression Pipeline

Decompression reverses the compression stages while preserving JPEG scan and restart semantics. The master decompressor selects one-pass or multi-pass output, including optional two-pass color quantization.

1. The source manager supplies compressed bytes.
2. The marker reader parses frame, scan, restart, application, and comment markers.
3. The input controller manages sequential or multi-scan input and reports progress through suspension or scan-completion statuses.
4. The entropy decoder reconstructs quantized coefficients.
5. The coefficient controller stores or streams coefficient blocks, using virtual arrays for multi-pass operation.
6. The inverse DCT dequantizes coefficients and produces component sample rows.
7. The main controller organizes sample rows into row groups and handles context rows.
8. The upsampler restores component dimensions and may combine upsampling with color conversion.
9. The color deconverter produces the requested output color space.
10. The post controller performs optional color quantization and writes application-visible scanlines.

```mermaid
flowchart TD
    Input["Compressed JPEG Stream"] --> Marker["Marker Reader and Input Controller"]
    Marker --> Entropy["Huffman or Arithmetic Decoder"]
    Entropy --> Coeff["Coefficient Controller"]
    Coeff --> InverseDct["Inverse DCT and Dequantization"]
    InverseDct --> Main["Main Sample Buffer Controller"]
    Main --> Upsample["Upsampler"]
    Upsample --> Convert["Color Deconverter"]
    Convert --> Quantize["Optional Color Quantizer"]
    Quantize --> Scanlines["Application Scanlines or Raw Samples"]
```

The decoder-side `d_derived_tbl` expands a public Huffman table into maximum-code, value-offset, and eight-bit lookahead tables. `bitread_perm_state` preserves the bit buffer across MCUs, while `bitread_working_state` holds the source cursor and temporary extraction state for a single decode operation. These structures support suspension without corrupting the caller's source state.

## Public Data Model

### Image And Component Description

`jpeg_component_info` describes each image component, including its identifier, sampling factors, quantization table, entropy-table selectors, DCT-scaled dimensions, and MCU geometry. The `jpeg_compress_struct` and `jpeg_decompress_struct` use arrays of these records to map image components to scans and MCUs.

The public image model also includes:

- `JQUANT_TBL`, which stores the 64 quantization values and whether a table has been written.
- `JHUFF_TBL`, which stores JPEG Huffman symbol counts and symbol ordering.
- `jpeg_scan_info`, which describes progressive spectral selection and successive approximation.
- `jpeg_marker_struct`, which stores optional COM and APP marker payloads retained by the decompressor.
- `jpeg_source_mgr` and `jpeg_destination_mgr`, which abstract input and output buffering.

### Lifecycle And State

The `global_state` field uses compression states such as `CSTATE_START`, `CSTATE_SCANNING`, and `CSTATE_STOPPING` to validate call order. Public lifecycle operations include `jpeg_create_compress`, `jpeg_create_decompress`, `jpeg_destroy_compress`, and `jpeg_destroy_decompress`.

A normal compression sequence is:

```text
Create error manager, then create compressor
Configure source image, defaults, quality, and destination
Start compression
Write scanlines or raw data
Finish compression
Destroy or abort the compressor
```

A normal decompression sequence is:

```text
Create error manager, then create decompressor
Attach a source manager
Read the JPEG header
Configure output color, scaling, and quantization
Start decompression
Read or skip scanlines, or read raw data
Finish decompression
Destroy or abort the decompressor
```

Applications must establish the error manager before creating a JPEG object. `jpeg_abort` and the type-specific abort functions release image-level state while allowing an object to be reused; destroy functions release the complete object.

## Internal Pipeline Contracts

`jpegint.h` defines the stable internal contracts between pipeline modules. Each contract contains lifecycle callbacks and data-processing callbacks, while implementations may append private state after the public fields.

| Contract | Responsibility |
| --- | --- |
| `jpeg_comp_master` | Selects compression passes and tracks pass startup and completion. |
| `jpeg_c_main_controller` | Buffers downsampled compression data and feeds the coefficient controller. |
| `jpeg_c_prep_controller` | Converts input rows into component sample row groups. |
| `jpeg_c_coef_controller` | Buffers and submits coefficient blocks. |
| `jpeg_color_converter` | Converts application pixels into the JPEG color space. |
| `jpeg_downsampler` | Applies component sampling and optional context-row processing. |
| `jpeg_forward_dct` | Produces quantized DCT coefficients. |
| `jpeg_entropy_encoder` | Encodes MCUs using Huffman or arithmetic coding. |
| `jpeg_marker_writer` | Writes JPEG headers, scans, markers, and trailers. |
| `jpeg_decomp_master` | Selects decompression passes and partial-image boundaries. |
| `jpeg_input_controller` | Consumes markers and controls scan input. |
| `jpeg_d_main_controller` | Buffers decoded component rows for postprocessing. |
| `jpeg_d_coef_controller` | Stores and supplies coefficient blocks to the output side. |
| `jpeg_d_post_controller` | Coordinates postprocessing and output buffering. |
| `jpeg_marker_reader` | Parses markers and restart information. |
| `jpeg_entropy_decoder` | Decodes coefficient blocks from the input bitstream. |
| `jpeg_inverse_dct` | Dequantizes coefficients and reconstructs sample rows. |
| `jpeg_upsampler` | Expands subsampled components and invokes or prepares color conversion. |
| `jpeg_color_deconverter` | Converts JPEG component samples into the requested output space. |
| `jpeg_color_quantizer` | Reduces output colors using one-pass or two-pass quantization. |

Initialization functions such as `jinit_compress_master`, `jinit_d_coef_controller`, `jinit_huff_decoder`, and `jinit_upsampler` construct these contracts and attach them to the master record. The initialization layer is therefore the dependency boundary between generic JPEG state and selected implementation strategies.

## Buffering And Memory Management

The memory manager distinguishes permanent allocations, image-lifetime allocations, and virtual arrays. The `jpeg_memory_mgr` interface provides small and large allocations, sample and block arrays, virtual sample and block arrays, realization, access, pool release, and complete self-destruction.

`jvirt_sarray_control` and `jvirt_barray_control` allow the codec to expose array-like storage even when the full image cannot remain in memory. The coefficient controller uses virtual block arrays for multi-scan decompression, while transformation code uses them as workspaces for DCT-domain operations.

The `backing_store_info` and `backing_store_struct` types in `jmemsys.h` isolate system-dependent storage. Their read, write, and close callbacks allow a memory manager to spill virtual arrays to temporary storage. `jpeg_mem_available`, `jpeg_open_backing_store`, `jpeg_mem_init`, and `jpeg_mem_term` define the available-memory and backing-store lifecycle.

```mermaid
flowchart LR
    Request["Virtual Array Request"] --> Budget["jpeg_mem_available"]
    Budget --> Resident["Resident Memory"]
    Budget --> Spill["Backing Store"]
    Resident --> Access["access_virt_sarray or access_virt_barray"]
    Spill --> Access
    Access --> Controller["Coefficient or Image Controller"]
```

`backing_store_info` contains function pointers rather than prescribing one storage technology. Typical implementations use a temporary file, while historical conditional branches support platform-specific memory managers.

## Progress And Error Handling

`jpeg_progress_mgr` reports work completed and total work for the current pass, together with completed and total pass counts. `cdjpeg_progress_mgr` extends it with extra-pass accounting for format conversion work performed by `cjpeg` or `djpeg`.

The progress callback is advisory and is invoked through the common JPEG object. Applications should not infer that every callback corresponds to one scanline; progress units are selected by the active codec module.

The error manager separates fatal errors, warnings, and trace output. Corrupt but recoverable input increments `num_warnings`; a caller can inspect that count after successful completion. The callback-based design lets an embedding application route diagnostics without changing codec internals.

## DCT-Domain Transformation

`jpeg_transform_info` describes lossless operations performed on coefficient arrays rather than decoded pixels. Supported operations include horizontal and vertical flips, transpose, transverse transpose, 90-, 180-, and 270-degree rotation, lossless cropping, optional trimming, and forced grayscale output.

The transform workflow is:

1. Read source coefficients with `jpeg_read_coefficients`.
2. Request virtual-array workspace with `jtransform_request_workspace`.
3. Adjust destination parameters with `jtransform_adjust_parameters`.
4. Execute the coefficient operation with `jtransform_execute_transform`.
5. Write the resulting coefficients with `jpeg_write_coefficients`.

JPEG dimensions are organized into iMCU boundaries. A transform can be imperfect when the source width or height ends in a partial iMCU. The `perfect` option rejects such cases, while `trim` discards untransformable edge blocks. The crop origin is consequently constrained by MCU geometry.

## TurboJPEG API

`turbojpeg.h` provides a higher-level, buffer-oriented interface over the codec. It is suited to callers that do not want to manage `jpeg_compress_struct` or `jpeg_decompress_struct` directly.

### Input And Output Representations

The API supports packed RGB, BGR, RGBX, BGRX, XBGR, XRGB, alpha-bearing variants, grayscale, and CMYK through `TJPF`. It also supports JPEG color spaces represented by `TJCS`, including YCbCr, grayscale, CMYK, and YCCK.

Planar YUV operations use `TJSAMP` subsampling modes. `tjMCUWidth` and `tjMCUHeight` describe the MCU dimensions for each mode, while `tjPlaneWidth`, `tjPlaneHeight`, `tjPlaneSizeYUV`, and `tjBufSizeYUV2` calculate plane geometry and allocation sizes.

### Main Operations

- `tjInitCompress`, `tjCompress2`, `tjCompressFromYUV`, and `tjCompressFromYUVPlanes` encode pixels or YUV planes into JPEG.
- `tjInitDecompress`, `tjDecompressHeader3`, `tjDecompress2`, `tjDecompressToYUV2`, and `tjDecompressToYUVPlanes` inspect or decode JPEG buffers.
- `tjEncodeYUV3` and `tjEncodeYUVPlanes` perform accelerated RGB-to-YUV conversion without JPEG encoding.
- `tjDecodeYUV` and `tjDecodeYUVPlanes` perform YUV-to-pixel conversion without JPEG decoding.
- `tjInitTransform` and `tjTransform` perform coefficient-domain JPEG transformations.
- `tjAlloc`, `tjFree`, `tjBufSize`, and `tjGetErrorStr` provide buffer and diagnostic support.

Scaling uses `tjscalingfactor` and the `TJSCALED` calculation. Buffer orientation, DCT selection, upsampling, and buffer reallocation are controlled by flags such as `TJFLAG_BOTTOMUP`, `TJFLAG_FASTUPSAMPLE`, `TJFLAG_FASTDCT`, `TJFLAG_ACCURATEDCT`, and `TJFLAG_NOREALLOC`.

## Format Adapter Interfaces

The `cjpeg_source_struct` and `djpeg_dest_struct` types define format-independent adapters for sample applications. A source adapter supplies `start_input`, `get_pixel_rows`, and `finish_input`; a destination adapter supplies `start_output`, `put_pixel_rows`, and `finish_output`. Both carry a file handle and a sample-row buffer.

`ppm_dest_struct` specializes the destination interface for PPM output by adding an I/O buffer, a pixel-row pointer, buffer width, and samples-per-row. Similar format-specific implementations are selected by the `jinit_read_*` and `jinit_write_*` declarations in `cdjpeg.h`.

These adapters sit beside, rather than inside, the core JPEG pipeline:

```mermaid
flowchart LR
    FileFormat["BMP, GIF, PPM, RLE, or Targa Adapter"] --> Source["cjpeg_source_struct"]
    Source --> Compress["JPEG Compression Pipeline"]
    Decompress["JPEG Decompression Pipeline"] --> Dest["djpeg_dest_struct"]
    Dest --> FileFormat
```

## Configuration And Portability

The headers use compile-time feature switches for progressive JPEG, arithmetic coding, block smoothing, multiple-scan files, PPM support, memory managers, and transformation support. `jpeglib.h` also defines limits for DCT blocks, quantization tables, Huffman tables, components, and sampling factors.

Portability-sensitive areas include:

- Bit-buffer width selection in `jdhuff.h`, which uses 64-bit storage when the platform supports it and otherwise falls back to 32-bit storage.
- Signed shifts and coefficient arithmetic, handled by `LEFT_SHIFT` and `RIGHT_SHIFT` conventions in `jpegint.h`.
- Binary stream modes, controlled by `READ_BINARY` and `WRITE_BINARY` in `cdjpeg.h`.
- Platform-specific backing storage selected through memory-manager configuration symbols.
- C and C++ linkage guards in the public headers.

The internal headers are not intended to be included by ordinary applications. Applications should prefer `jpeglib.h` or `turbojpeg.h`; internal structures can change as implementation details evolve.

## Operational Considerations

### Performance

The codec avoids unnecessary copying where possible. The upsampler can point full-size component buffers directly at input data, Huffman decoding uses lookahead tables for short codes, and TurboJPEG can use accelerated color conversion and DCT paths. Callers should provide correctly sized pitches, strides, and MCU-aligned YUV buffers when possible to avoid intermediate copies.

### Memory

Multi-pass decompression, progressive images, two-pass color quantization, and DCT-domain transformations can require virtual arrays. Applications with strict memory budgets should configure the JPEG memory limit and account for backing-store I/O.

### Correctness

Callers must respect the lifecycle state machine and must not modify private fields in the master records or transform workspace after initialization. They must also honor component sampling, MCU alignment, output scaling, plane stride, and buffer ownership rules. TurboJPEG destination buffers may be reallocated unless `TJFLAG_NOREALLOC` is selected; callers should inspect returned pointers and sizes and release library-allocated buffers with `tjFree`.

## Component Reference

The core component groups represented by this module are:

- Public API and object records: `jpeglib.h`, including JPEG master records, tables, source and destination managers, progress, memory, and virtual-array types.
- Internal pipeline contracts: `jpegint.h`, including compression and decompression controllers, entropy, marker, DCT, color, sampling, and quantization interfaces.
- Compression entropy state: `jchuff.h`, including `c_derived_tbl`.
- Decompression entropy state: `jdhuff.h`, including `d_derived_tbl`, `bitread_perm_state`, and `bitread_working_state`.
- Decompression buffering: `jdcoefct.h`, `jdmainct.h`, `jdmaster.h`, and `jdsample.h`.
- Memory and backing storage: `jmemsys.h`, including `backing_store_info` and `backing_store_struct`.
- Sample application adapters: `cdjpeg.h` and `wrppm.h`.
- DCT-domain transforms: `transupp.h`, including `jpeg_transform_info`.
- In-memory and planar image API: `turbojpeg.h`, including `tjscalingfactor`, `tjregion`, and `tjtransform`.

Together, these declarations define the contracts that let MeshAgent use JPEG encoding, decoding, scaling, YUV conversion, and lossless transformation consistently across the image-producing parts of the system.