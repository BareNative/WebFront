// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// WebFront — components/video
// Role: H.264 on the video encoder of a Linux GPU through VA-API (AMD, Intel and others).
// Thread: worker-safe | Alloc: unrestricted
// LLM: libva is loaded at run time; the SPS written here and the VA parameter buffers must say the same thing

#pragma once

#include "Encoder.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <string>

#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <va/va.h>
#include <va/va_drm.h>
#include <va/va_enc_h264.h>

namespace webfront::video {
namespace vaapi {

/// The functions of libva, loaded when the first encoder is made: a program built with it starts without it.
struct Library {
    decltype(&::vaGetDisplayDRM)          getDisplay       = nullptr;
    decltype(&::vaInitialize)             initialize       = nullptr;
    decltype(&::vaTerminate)              terminate        = nullptr;
    decltype(&::vaErrorStr)               errorString      = nullptr;
    decltype(&::vaSetInfoCallback)        setInfoCallback  = nullptr;
    decltype(&::vaSetErrorCallback)       setErrorCallback = nullptr;
    decltype(&::vaQueryConfigEntrypoints) queryEntrypoints = nullptr;
    decltype(&::vaMaxNumEntrypoints)      maxEntrypoints   = nullptr;
    decltype(&::vaGetConfigAttributes)    getAttributes    = nullptr;
    decltype(&::vaCreateConfig)           createConfig     = nullptr;
    decltype(&::vaDestroyConfig)          destroyConfig    = nullptr;
    decltype(&::vaCreateSurfaces)         createSurfaces   = nullptr;
    decltype(&::vaDestroySurfaces)        destroySurfaces  = nullptr;
    decltype(&::vaCreateContext)          createContext    = nullptr;
    decltype(&::vaDestroyContext)         destroyContext   = nullptr;
    decltype(&::vaCreateBuffer)           createBuffer     = nullptr;
    decltype(&::vaDestroyBuffer)          destroyBuffer    = nullptr;
    decltype(&::vaMapBuffer)              mapBuffer        = nullptr;
    decltype(&::vaUnmapBuffer)            unmapBuffer      = nullptr;
    decltype(&::vaCreateImage)            createImage      = nullptr;
    decltype(&::vaDeriveImage)            deriveImage      = nullptr;
    decltype(&::vaDestroyImage)           destroyImage     = nullptr;
    decltype(&::vaPutImage)               putImage         = nullptr;
    decltype(&::vaBeginPicture)           beginPicture     = nullptr;
    decltype(&::vaRenderPicture)          renderPicture    = nullptr;
    decltype(&::vaEndPicture)             endPicture       = nullptr;
    decltype(&::vaSyncSurface)            syncSurface      = nullptr;

    static const Library& instance() {
        static const Library library;
        return library;
    }

private:
    Library() {
        void* core = open("libva.so.2");
        void* drm  = open("libva-drm.so.2");
        load(drm, getDisplay, "vaGetDisplayDRM");
        load(core, initialize, "vaInitialize");
        load(core, terminate, "vaTerminate");
        load(core, errorString, "vaErrorStr");
        load(core, setInfoCallback, "vaSetInfoCallback");
        load(core, setErrorCallback, "vaSetErrorCallback");
        load(core, queryEntrypoints, "vaQueryConfigEntrypoints");
        load(core, maxEntrypoints, "vaMaxNumEntrypoints");
        load(core, getAttributes, "vaGetConfigAttributes");
        load(core, createConfig, "vaCreateConfig");
        load(core, destroyConfig, "vaDestroyConfig");
        load(core, createSurfaces, "vaCreateSurfaces");
        load(core, destroySurfaces, "vaDestroySurfaces");
        load(core, createContext, "vaCreateContext");
        load(core, destroyContext, "vaDestroyContext");
        load(core, createBuffer, "vaCreateBuffer");
        load(core, destroyBuffer, "vaDestroyBuffer");
        load(core, mapBuffer, "vaMapBuffer");
        load(core, unmapBuffer, "vaUnmapBuffer");
        load(core, createImage, "vaCreateImage");
        load(core, deriveImage, "vaDeriveImage");
        load(core, destroyImage, "vaDestroyImage");
        load(core, putImage, "vaPutImage");
        load(core, beginPicture, "vaBeginPicture");
        load(core, renderPicture, "vaRenderPicture");
        load(core, endPicture, "vaEndPicture");
        load(core, syncSurface, "vaSyncSurface");
    }

    static void* open(const char* name) {
        void* library = dlopen(name, RTLD_NOW | RTLD_LOCAL);
        if (!library)
            throw Unavailable(std::string("VA-API: no ") + name);
        return library;
    }

    template <typename Function>
    static void load(void* library, Function& function, const char* name) {
        function = reinterpret_cast<Function>(dlsym(library, name));
        if (!function)
            throw Unavailable(std::string("VA-API: no ") + name);
    }
};

/// Writes the bits of a parameter set, then the NAL unit that carries them.
class BitWriter {
public:
    void bits(std::uint32_t value, int count) {
        for (int bit = count - 1; bit >= 0; --bit) {
            if (used % 8 == 0)
                bytes.push_back(0);
            bytes.back() = static_cast<std::uint8_t>(bytes.back() | (((value >> bit) & 1U) << (7 - used % 8)));
            ++used;
        }
    }

    void flag(bool value) {
        bits(value ? 1U : 0U, 1);
    }

    /// Exp-Golomb.
    void unsignedCode(std::uint32_t value) {
        const auto coded  = value + 1;
        int        length = 0;
        while (coded >> length)
            ++length;
        bits(0, length - 1);
        bits(coded, length);
    }

    void signedCode(int value) {
        unsignedCode(static_cast<std::uint32_t>(value <= 0 ? -2 * value : 2 * value - 1));
    }

    /// The NAL unit with its start code: stop bit added, and a 3 wherever the payload would look like a start code.
    std::vector<std::uint8_t> unit(std::uint8_t header) {
        flag(true);
        std::vector<std::uint8_t> result{0, 0, 0, 1, header};
        int                       zeros = 0;
        for (const auto byte : bytes) {
            if (zeros >= 2 && byte <= 3) {
                result.push_back(3);
                zeros = 0;
            }
            result.push_back(byte);
            zeros = byte == 0 ? zeros + 1 : 0;
        }
        return result;
    }

private:
    std::vector<std::uint8_t> bytes;
    int                       used = 0;
};

/// What the two parameter sets of a stream say.
struct Stream {
    int width   = 0;
    int height  = 0;
    int profile = 66;  // baseline, constrained
    int level   = 31;
    // 26 and no slice delta: the D3D12 driver writes its own PPS with that value, whatever the application asks.
    int           initialQp = 26;
    constexpr int widthInMbs() const {
        return (width + 15) / 16;
    }
    constexpr int heightInMbs() const {
        return (height + 15) / 16;
    }
};

/// The lowest level of H.264 (table A-1) that holds the image, in size, in side and at 60 images a second.
inline int levelFor(int width, int height) {
    struct Level {
        int          number;
        std::int64_t perSecond, perImage;  // macroblocks
    };
    constexpr std::array<Level, 10> levels{
        {{31, 108'000, 3'600},
         {32, 216'000, 5'120},
         {40, 245'760, 8'192},
         {42, 522'240, 8'704},
         {50, 589'824, 22'080},
         {51, 983'040, 36'864},
         {52, 2'073'600, 36'864},
         {60, 4'177'920, 139'264},
         {61, 8'355'840, 139'264},
         {62, 16'711'680, 139'264}}
    };
    const std::int64_t across = (width + 15) / 16, down = (height + 15) / 16, image = across * down;
    for (const auto& level : levels)
        if (image <= level.perImage && image * 60 <= level.perSecond && across * across <= 8 * level.perImage && down * down <= 8 * level.perImage)
            return level.number;
    return 62;
}

inline std::vector<std::uint8_t> sequenceParameters(const Stream& stream) {
    BitWriter set;
    set.bits(static_cast<std::uint32_t>(stream.profile), 8);
    set.bits(stream.profile == 66 ? 0xc0U : 0x40U, 8);  // constraint flags
    set.bits(static_cast<std::uint32_t>(stream.level), 8);
    set.unsignedCode(0);                                // seq_parameter_set_id
    set.unsignedCode(4);                                // log2_max_frame_num_minus4
    set.unsignedCode(2);                                // pic_order_cnt_type: the order of the images is the order of decoding
    set.unsignedCode(1);                                // max_num_ref_frames
    set.flag(false);                                    // gaps_in_frame_num_value_allowed
    set.unsignedCode(static_cast<std::uint32_t>(stream.widthInMbs() - 1));
    set.unsignedCode(static_cast<std::uint32_t>(stream.heightInMbs() - 1));
    set.flag(true);  // frame_mbs_only
    set.flag(true);  // direct_8x8_inference
    const int  right    = (stream.widthInMbs() * 16 - stream.width) / 2;
    const int  bottom   = (stream.heightInMbs() * 16 - stream.height) / 2;
    const bool cropping = right != 0 || bottom != 0;
    set.flag(cropping);
    if (cropping) {
        set.unsignedCode(0);
        set.unsignedCode(static_cast<std::uint32_t>(right));
        set.unsignedCode(0);
        set.unsignedCode(static_cast<std::uint32_t>(bottom));
    }
    set.flag(true);   // vui_parameters_present
    set.flag(false);  // aspect_ratio_info
    set.flag(false);  // overscan_info
    set.flag(true);   // video_signal_type
    set.bits(5, 3);   // unspecified format
    set.flag(false);  // limited range
    set.flag(true);   // colour_description
    set.bits(6, 8);   // BT.601 primaries, transfer and matrix
    set.bits(6, 8);
    set.bits(6, 8);
    set.flag(false);  // chroma_loc_info
    set.flag(false);  // timing_info
    set.flag(false);  // nal_hrd_parameters
    set.flag(false);  // vcl_hrd_parameters
    set.flag(false);  // pic_struct_present
    set.flag(true);   // bitstream_restriction: a decoder gives each image at once
    set.flag(true);   // motion_vectors_over_pic_boundaries
    set.unsignedCode(0);
    set.unsignedCode(0);
    set.unsignedCode(16);  // log2_max_mv_length_horizontal
    set.unsignedCode(16);
    set.unsignedCode(0);   // max_num_reorder_frames
    set.unsignedCode(1);   // max_dec_frame_buffering
    return set.unit(0x67);
}

inline std::vector<std::uint8_t> pictureParameters(const Stream& stream) {
    BitWriter set;
    set.unsignedCode(0);  // pic_parameter_set_id
    set.unsignedCode(0);  // seq_parameter_set_id
    set.flag(false);      // entropy_coding_mode: CAVLC
    set.flag(false);      // bottom_field_pic_order_in_frame_present
    set.unsignedCode(0);  // num_slice_groups_minus1
    set.unsignedCode(0);  // num_ref_idx_l0_default_active_minus1
    set.unsignedCode(0);  // num_ref_idx_l1_default_active_minus1
    set.flag(false);      // weighted_pred
    set.bits(0, 2);       // weighted_bipred_idc
    set.signedCode(stream.initialQp - 26);
    set.signedCode(0);    // pic_init_qs_minus26
    set.signedCode(0);    // chroma_qp_index_offset
    set.flag(true);       // deblocking_filter_control_present
    set.flag(false);      // constrained_intra_pred
    set.flag(false);      // redundant_pic_cnt_present
    return set.unit(0x68);
}

/// Whether the Annex B access unit holds a NAL unit of that type.
inline bool holds(std::span<const std::uint8_t> bytes, int type) {
    for (std::size_t at = 0; at + 3 < bytes.size(); ++at)
        if (bytes[at] == 0 && bytes[at + 1] == 0 && bytes[at + 2] == 1 && (bytes[at + 3] & 0x1f) == type)
            return true;
    return false;
}

/// Some drivers leave a parameter set to the application: gives a keyframe whichever it lacks, the sequence parameters
/// first and the picture parameters before the slice.
inline void complete(std::vector<std::uint8_t>& keyframe, const std::vector<std::uint8_t>& sequence, const std::vector<std::uint8_t>& picture) {
    if (!holds(keyframe, 8)) {
        std::size_t slice = 0;
        while (slice + 3 < keyframe.size()
               && !(keyframe[slice] == 0 && keyframe[slice + 1] == 0 && keyframe[slice + 2] == 1 && (keyframe[slice + 3] & 0x1f) == 5))
            ++slice;
        if (slice > 0 && slice + 3 < keyframe.size() && keyframe[slice - 1] == 0)
            --slice;  // the start code of four bytes
        keyframe.insert(keyframe.begin() + static_cast<std::ptrdiff_t>(std::min(slice, keyframe.size())), picture.begin(), picture.end());
    }
    if (!holds(keyframe, 7))
        keyframe.insert(keyframe.begin(), sequence.begin(), sequence.end());
}

class Session final : public Encoder {
public:
    Session(int imageWidth, int imageHeight) : va(Library::instance()) {
        stream.width  = detail::evenSize(imageWidth);
        stream.height = detail::evenSize(imageHeight);
        stream.level  = levelFor(stream.width, stream.height);
        // The first render node whose driver encodes these images.
        std::string reasons = "VA-API: no render node";
        for (int node = 128; node < 136; ++node) {
            const auto path = "/dev/dri/renderD" + std::to_string(node);
            if (access(path.c_str(), F_OK) != 0)
                continue;
            try {
                openDevice(path);
                return;
            } catch (const std::runtime_error& error) {
                reasons += "; " + path + ": " + error.what();
                close();
            }
        }
        throw Unavailable(reasons);
    }

    ~Session() override {
        close();
    }

    std::string_view name() const noexcept override {
        return "VA-API";
    }

    Packet encode(std::span<const std::uint8_t> rgba) override {
        if (rgba.size() != static_cast<std::size_t>(stream.width) * static_cast<std::size_t>(stream.height) * 4)
            throw std::invalid_argument("VA-API: the image does not have the size of the encoder");
        upload(rgba);

        const bool idr           = frames == 0;
        const int  current       = static_cast<int>(frames % 2);  // the two reconstructed surfaces take turns
        const auto reconstructed = surfaces[static_cast<std::size_t>(1 + current)];
        const auto previous      = surfaces[static_cast<std::size_t>(2 - current)];
        const auto frameNumber   = static_cast<std::uint32_t>(frames % 256);

        VAPictureH264 invalid{};
        invalid.picture_id = VA_INVALID_SURFACE;
        invalid.flags      = VA_PICTURE_H264_INVALID;
        VAPictureH264 reference{};
        reference.picture_id          = previous;
        reference.frame_idx           = static_cast<std::uint32_t>((frames + 255) % 256);
        reference.flags               = VA_PICTURE_H264_SHORT_TERM_REFERENCE;
        reference.TopFieldOrderCnt    = static_cast<std::int32_t>(2 * (frames > 0 ? frames - 1 : 0));
        reference.BottomFieldOrderCnt = reference.TopFieldOrderCnt;

        VAEncSequenceParameterBufferH264 sequence{};
        sequence.level_idc                                 = static_cast<std::uint8_t>(stream.level);
        sequence.intra_period                              = 0x7fffffff;
        sequence.intra_idr_period                          = 0x7fffffff;
        sequence.ip_period                                 = 1;
        sequence.max_num_ref_frames                        = 1;
        sequence.picture_width_in_mbs                      = static_cast<std::uint16_t>(stream.widthInMbs());
        sequence.picture_height_in_mbs                     = static_cast<std::uint16_t>(stream.heightInMbs());
        sequence.seq_fields.bits.chroma_format_idc         = 1;
        sequence.seq_fields.bits.frame_mbs_only_flag       = 1;
        sequence.seq_fields.bits.direct_8x8_inference_flag = 1;
        sequence.seq_fields.bits.log2_max_frame_num_minus4 = 4;
        sequence.seq_fields.bits.pic_order_cnt_type        = 2;
        sequence.frame_crop_right_offset                   = static_cast<std::uint32_t>((stream.widthInMbs() * 16 - stream.width) / 2);
        sequence.frame_crop_bottom_offset                  = static_cast<std::uint32_t>((stream.heightInMbs() * 16 - stream.height) / 2);
        sequence.frame_cropping_flag                       = sequence.frame_crop_right_offset != 0 || sequence.frame_crop_bottom_offset != 0;

        VAEncPictureParameterBufferH264 picture{};
        picture.CurrPic.picture_id          = reconstructed;
        picture.CurrPic.frame_idx           = frameNumber;
        picture.CurrPic.TopFieldOrderCnt    = static_cast<std::int32_t>(2 * frames);
        picture.CurrPic.BottomFieldOrderCnt = picture.CurrPic.TopFieldOrderCnt;
        std::fill(std::begin(picture.ReferenceFrames), std::end(picture.ReferenceFrames), invalid);
        if (!idr)
            picture.ReferenceFrames[0] = reference;
        picture.coded_buf                                              = coded;
        picture.frame_num                                              = static_cast<std::uint16_t>(frameNumber);
        picture.pic_init_qp                                            = static_cast<std::uint8_t>(stream.initialQp);
        picture.pic_fields.bits.idr_pic_flag                           = idr ? 1U : 0U;
        picture.pic_fields.bits.reference_pic_flag                     = 1;
        picture.pic_fields.bits.deblocking_filter_control_present_flag = 1;

        VAEncSliceParameterBufferH264 slice{};
        slice.num_macroblocks = static_cast<std::uint32_t>(stream.widthInMbs() * stream.heightInMbs());
        slice.macroblock_info = VA_INVALID_ID;
        slice.slice_type      = idr ? 2 : 0;  // I or P
        std::fill(std::begin(slice.RefPicList0), std::end(slice.RefPicList0), invalid);
        std::fill(std::begin(slice.RefPicList1), std::end(slice.RefPicList1), invalid);
        if (!idr)
            slice.RefPicList0[0] = reference;

        Buffers buffers{va, display, context};
        if (idr)
            buffers.add(VAEncSequenceParameterBufferType, sequence);
        buffers.add(VAEncPictureParameterBufferType, picture);
        if (idr) {
            if (packed & VA_ENC_PACKED_HEADER_SEQUENCE)
                buffers.addHeader(VAEncPackedHeaderSequence, sequenceParameters(stream));
            if (packed & VA_ENC_PACKED_HEADER_PICTURE)
                buffers.addHeader(VAEncPackedHeaderPicture, pictureParameters(stream));
        }
        buffers.add(VAEncSliceParameterBufferType, slice);

        check(va.beginPicture(display, context, surfaces[0]), "vaBeginPicture");
        const auto rendered = va.renderPicture(display, context, buffers.data(), buffers.size());
        const auto ended    = va.endPicture(display, context);
        check(rendered, "vaRenderPicture");
        check(ended, "vaEndPicture");
        check(va.syncSurface(display, surfaces[0]), "vaSyncSurface");

        Packet packet{collect(), idr};
        if (idr)
            complete(packet.bytes, sequenceParameters(stream), pictureParameters(stream));
        ++frames;
        return packet;
    }

private:
    /// The parameter buffers of one image, destroyed with it.
    class Buffers {
    public:
        Buffers(const Library& library, VADisplay owner, VAContextID in) : va(library), display(owner), context(in) { }
        Buffers(const Buffers&)            = delete;
        Buffers& operator=(const Buffers&) = delete;
        ~Buffers() {
            for (std::size_t index = 0; index < count; ++index)
                va.destroyBuffer(display, ids[index]);
        }

        template <typename Value>
        void add(VABufferType type, Value value) {
            create(type, sizeof(Value), &value);
        }

        void addHeader(VAEncPackedHeaderType type, std::vector<std::uint8_t> bytes) {
            VAEncPackedHeaderParameterBuffer header{};
            header.type                = type;
            header.bit_length          = static_cast<std::uint32_t>(bytes.size() * 8);
            header.has_emulation_bytes = 1;
            create(VAEncPackedHeaderParameterBufferType, sizeof(header), &header);
            create(VAEncPackedHeaderDataBufferType, bytes.size(), bytes.data());
        }

        VABufferID* data() {
            return ids.data();
        }
        int size() const {
            return static_cast<int>(count);
        }

    private:
        const Library&            va;
        VADisplay                 display;
        VAContextID               context;
        std::array<VABufferID, 8> ids{};
        std::size_t               count = 0;

        void create(VABufferType type, std::size_t size, void* bytes) {
            auto&      id     = ids.at(count);
            const auto status = va.createBuffer(display, context, type, static_cast<unsigned>(size), 1, bytes, &id);
            if (status != VA_STATUS_SUCCESS)
                throw std::runtime_error(std::string("VA-API: vaCreateBuffer: ") + va.errorString(status));
            ++count;
        }
    };

    const Library&             va;
    Stream                     stream;
    int                        device  = -1;
    VADisplay                  display = nullptr;
    VAConfigID                 config  = VA_INVALID_ID;
    VAContextID                context = VA_INVALID_ID;
    std::array<VASurfaceID, 3> surfaces{VA_INVALID_SURFACE, VA_INVALID_SURFACE, VA_INVALID_SURFACE};  // input, 2 reconstructed
    VABufferID                 coded  = VA_INVALID_ID;
    VAImage                    image  = emptyImage();
    unsigned                   packed = 0;
    std::uint64_t              frames = 0;

    static VAImage emptyImage() {
        VAImage empty{};
        empty.image_id = VA_INVALID_ID;
        return empty;
    }

    void check(VAStatus status, const char* call) const {
        if (status != VA_STATUS_SUCCESS)
            throw std::runtime_error(std::string("VA-API: ") + call + ": " + va.errorString(status));
    }

    static void silence(void*, const char*) { }

    void openDevice(const std::string& path) {
        device = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
        if (device < 0)
            throw std::runtime_error("cannot open it (is the user in the group of that device?)");
        display = va.getDisplay(device);
        if (!display)
            throw std::runtime_error("no VA display");
        // libva writes to the console by itself; what fails is reported here.
        va.setInfoCallback(display, &Session::silence, nullptr);
        va.setErrorCallback(display, &Session::silence, nullptr);
        int major = 0, minor = 0;
        check(va.initialize(display, &major, &minor), "vaInitialize");

        // The first way to encode that takes these images at a constant quality, baseline before main.
        VAProfile                     profile    = VAProfileNone;
        VAEntrypoint                  entrypoint = {};
        std::array<VAConfigAttrib, 3> wanted{};
        for (const auto candidate : {VAProfileH264ConstrainedBaseline, VAProfileH264Main})
            for (const auto way : entrypointsOf(candidate)) {
                std::array<VAConfigAttrib, 3> offered{
                    {{VAConfigAttribRTFormat, 0}, {VAConfigAttribRateControl, 0}, {VAConfigAttribEncPackedHeaders, 0}}
                };
                if (profile == VAProfileNone && va.getAttributes(display, candidate, way, offered.data(), static_cast<int>(offered.size())) == VA_STATUS_SUCCESS
                    && (offered[0].value & VA_RT_FORMAT_YUV420) && (offered[1].value & VA_RC_CQP)) {
                    profile    = candidate;
                    entrypoint = way;
                    wanted     = offered;
                }
            }
        if (profile == VAProfileNone)
            throw std::runtime_error("its driver has no H.264 encoder of YUV 4:2:0 at a constant quality");
        stream.profile = profile == VAProfileH264Main ? 77 : 66;

        packed          = wanted[2].value == VA_ATTRIB_NOT_SUPPORTED ? 0 : wanted[2].value & (VA_ENC_PACKED_HEADER_SEQUENCE | VA_ENC_PACKED_HEADER_PICTURE);
        wanted[0].value = VA_RT_FORMAT_YUV420;
        wanted[1].value = VA_RC_CQP;
        wanted[2].value = packed;
        check(va.createConfig(display, profile, entrypoint, wanted.data(), packed ? 3 : 2, &config), "vaCreateConfig");

        const auto width  = static_cast<unsigned>(stream.widthInMbs() * 16);
        const auto height = static_cast<unsigned>(stream.heightInMbs() * 16);
        check(va.createSurfaces(display, VA_RT_FORMAT_YUV420, width, height, surfaces.data(), static_cast<unsigned>(surfaces.size()), nullptr, 0),
              "vaCreateSurfaces");
        check(va.createContext(display,
                               config,
                               static_cast<int>(width),
                               static_cast<int>(height),
                               VA_PROGRESSIVE,
                               surfaces.data(),
                               static_cast<int>(surfaces.size()),
                               &context),
              "vaCreateContext");
        check(va.createBuffer(display, context, VAEncCodedBufferType, width * height * 3 / 2 + 4096, 1, nullptr, &coded), "vaCreateBuffer");
        VAImageFormat format{};
        format.fourcc         = VA_FOURCC_NV12;
        format.byte_order     = VA_LSB_FIRST;
        format.bits_per_pixel = 12;
        check(va.createImage(display, &format, static_cast<int>(width), static_cast<int>(height), &image), "vaCreateImage");
    }

    /// The ways the driver encodes that profile, the full one before the low power one.
    std::vector<VAEntrypoint> entrypointsOf(VAProfile profile) const {
        std::vector<VAEntrypoint> points(static_cast<std::size_t>(std::max(va.maxEntrypoints(display), 1)));
        int                       count = 0;
        if (va.queryEntrypoints(display, profile, points.data(), &count) != VA_STATUS_SUCCESS)
            return {};
        points.resize(static_cast<std::size_t>(count));
        std::vector<VAEntrypoint> encoding;
        for (const auto wanted : {VAEntrypointEncSlice, VAEntrypointEncSliceLP})
            if (std::ranges::find(points, wanted) != points.end())
                encoding.push_back(wanted);
        return encoding;
    }

    /// Into the input surface itself when the driver shows it as NV12, through an image otherwise. The D3D12 driver of
    /// Mesa (WSL) drops the luma plane of vaPutImage, and gives the surface.
    void upload(std::span<const std::uint8_t> rgba) {
        VAImage    direct  = emptyImage();
        const bool derived = va.deriveImage(display, surfaces[0], &direct) == VA_STATUS_SUCCESS;
        if (derived && direct.format.fourcc == VA_FOURCC_NV12) {
            try {
                write(direct, rgba);
            } catch (...) {
                va.destroyImage(display, direct.image_id);
                throw;
            }
            check(va.destroyImage(display, direct.image_id), "vaDestroyImage");
            return;
        }
        if (derived)
            va.destroyImage(display, direct.image_id);
        write(image, rgba);
        const auto width  = static_cast<unsigned>(stream.width);
        const auto height = static_cast<unsigned>(stream.height);
        check(va.putImage(display, surfaces[0], image.image_id, 0, 0, width, height, 0, 0, width, height), "vaPutImage");
    }

    /// BT.601, limited range, as NV12.
    void write(const VAImage& target, std::span<const std::uint8_t> rgba) {
        void* mapped = nullptr;
        check(va.mapBuffer(display, target.buf, &mapped), "vaMapBuffer");
        auto* base = static_cast<std::uint8_t*>(mapped);
        if (base) {
            const auto width = static_cast<std::size_t>(stream.width);
            const auto at    = [&](std::size_t x, std::size_t y) {
                return rgba.data() + 4 * (y * width + x);
            };
            for (std::size_t y = 0; y < static_cast<std::size_t>(stream.height); ++y) {
                auto* row = base + target.offsets[0] + y * target.pitches[0];
                for (std::size_t x = 0; x < width; ++x) {
                    const auto* pixel = at(x, y);
                    row[x]            = static_cast<std::uint8_t>(((66 * pixel[0] + 129 * pixel[1] + 25 * pixel[2] + 128) >> 8) + 16);
                }
            }
            for (std::size_t y = 0; y < static_cast<std::size_t>(stream.height); y += 2) {
                auto* row = base + target.offsets[1] + y / 2 * target.pitches[1];
                for (std::size_t x = 0; x < width; x += 2) {
                    int red = 0, green = 0, blue = 0;
                    for (const auto* pixel : {at(x, y), at(x + 1, y), at(x, y + 1), at(x + 1, y + 1)}) {
                        red   += pixel[0];
                        green += pixel[1];
                        blue  += pixel[2];
                    }
                    row[x]     = static_cast<std::uint8_t>(((-38 * red - 74 * green + 112 * blue + 512) >> 10) + 128);
                    row[x + 1] = static_cast<std::uint8_t>(((112 * red - 94 * green - 18 * blue + 512) >> 10) + 128);
                }
            }
        }
        check(va.unmapBuffer(display, target.buf), "vaUnmapBuffer");
        if (!base)
            throw std::runtime_error("VA-API: the image has no memory");
    }

    std::vector<std::uint8_t> collect() {
        void* mapped = nullptr;
        check(va.mapBuffer(display, coded, &mapped), "vaMapBuffer");
        std::vector<std::uint8_t> bytes;
        bool                      overflow = false;
        for (auto* segment = static_cast<const VACodedBufferSegment*>(mapped); segment; segment = static_cast<const VACodedBufferSegment*>(segment->next)) {
            overflow          = overflow || (segment->status & VA_CODED_BUF_STATUS_SLICE_OVERFLOW_MASK) != 0;
            const auto* start = static_cast<const std::uint8_t*>(segment->buf);
            bytes.insert(bytes.end(), start, start + segment->size);
        }
        check(va.unmapBuffer(display, coded), "vaUnmapBuffer");
        if (overflow || bytes.empty())
            throw std::runtime_error("VA-API: the encoder gave no complete packet");
        return bytes;
    }

    void close() noexcept {
        if (display) {
            if (image.image_id != VA_INVALID_ID)
                va.destroyImage(display, image.image_id);
            if (coded != VA_INVALID_ID)
                va.destroyBuffer(display, coded);
            if (context != VA_INVALID_ID)
                va.destroyContext(display, context);
            if (surfaces[0] != VA_INVALID_SURFACE)
                va.destroySurfaces(display, surfaces.data(), static_cast<int>(surfaces.size()));
            if (config != VA_INVALID_ID)
                va.destroyConfig(display, config);
            va.terminate(display);
        }
        if (device >= 0)
            ::close(device);
        image = emptyImage();
        coded = context = config = VA_INVALID_ID;
        surfaces                 = {VA_INVALID_SURFACE, VA_INVALID_SURFACE, VA_INVALID_SURFACE};
        display                  = nullptr;
        device                   = -1;
    }
};

}  // namespace vaapi

/// An H.264 encoder of VA-API. Throws Unavailable when no render node of this machine encodes these images.
inline std::unique_ptr<Encoder> makeVaapiEncoder(int width, int height) {
    return std::make_unique<vaapi::Session>(width, height);
}

}  // namespace webfront::video
