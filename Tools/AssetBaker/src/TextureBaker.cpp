#include "ixion/baker/TextureBaker.h"

#include <astcenc.h>
#include <bc7enc.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>

namespace ixion::tools {
namespace {

constexpr u32 AlignUpU32(u32 value, u32 alignment) noexcept {
    return (value + alignment - 1U) & ~(alignment - 1U);
}

void SetErr(std::string* outError, std::string_view msg) noexcept {
    if (outError != nullptr) {
        try {
            *outError = std::string(msg);
        } catch (...) {
        }
    }
}

f32 SrgbByteToLinear(u8 srgb) noexcept {
    const f32 c = static_cast<f32>(srgb) / 255.0f;
    if (c <= 0.04045f) {
        return c / 12.92f;
    }
    return std::pow((c + 0.055f) / 1.055f, 2.4f);
}

u8 LinearToSrgbByte(f32 linear) noexcept {
    const f32 clamped = std::clamp(linear, 0.0f, 1.0f);
    const f32 srgb = (clamped <= 0.0031308f)
                         ? (clamped * 12.92f)
                         : (1.055f * std::pow(clamped, 1.0f / 2.4f) - 0.055f);
    return static_cast<u8>(std::clamp(std::lround(srgb * 255.0f), 0L, 255L));
}

u8 FloatToUnormByte(f32 v) noexcept {
    return static_cast<u8>(std::clamp(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f), 0L, 255L));
}

std::array<f32, 4> SampleBilinear(const ImageData& img, f32 u, f32 v, bool isSrgb) noexcept {
    const f32 x = std::clamp(u, 0.0f, 1.0f) * static_cast<f32>(img.width - 1U);
    const f32 y = std::clamp(v, 0.0f, 1.0f) * static_cast<f32>(img.height - 1U);

    const u32 x0 = static_cast<u32>(std::floor(x));
    const u32 y0 = static_cast<u32>(std::floor(y));
    const u32 x1 = std::min(x0 + 1U, img.width - 1U);
    const u32 y1 = std::min(y0 + 1U, img.height - 1U);

    const f32 fx = x - static_cast<f32>(x0);
    const f32 fy = y - static_cast<f32>(y0);

    auto fetch = [&](u32 px, u32 py) -> std::array<f32, 4> {
        const usize idx = (static_cast<usize>(py) * static_cast<usize>(img.width) + static_cast<usize>(px)) * 4ULL;
        const u8*   p   = img.pixels.data() + idx;
        if (isSrgb) {
            return {
                SrgbByteToLinear(p[0]),
                SrgbByteToLinear(p[1]),
                SrgbByteToLinear(p[2]),
                static_cast<f32>(p[3]) / 255.0f
            };
        }
        return {
            static_cast<f32>(p[0]) / 255.0f,
            static_cast<f32>(p[1]) / 255.0f,
            static_cast<f32>(p[2]) / 255.0f,
            static_cast<f32>(p[3]) / 255.0f
        };
    };

    const auto c00 = fetch(x0, y0);
    const auto c10 = fetch(x1, y0);
    const auto c01 = fetch(x0, y1);
    const auto c11 = fetch(x1, y1);

    std::array<f32, 4> out{};
    for (usize c = 0U; c < 4U; ++c) {
        const f32 top = c00[c] + fx * (c10[c] - c00[c]);
        const f32 bot = c01[c] + fx * (c11[c] - c01[c]);
        out[c] = top + fy * (bot - top);
    }
    return out;
}

ImageData ResizeImageBilinear(const ImageData& src,
                              u32 dstWidth,
                              u32 dstHeight,
                              bool isSrgb,
                              bool isNormalMap) {
    ImageData dst{};
    dst.width    = std::max(dstWidth, 1U);
    dst.height   = std::max(dstHeight, 1U);
    dst.channels = 4U;
    dst.pixels.resize(static_cast<usize>(dst.width) * static_cast<usize>(dst.height) * 4ULL);

    for (u32 y = 0U; y < dst.height; ++y) {
        const f32 v = (dst.height > 1U)
                          ? (static_cast<f32>(y) / static_cast<f32>(dst.height - 1U))
                          : 0.0f;
        for (u32 x = 0U; x < dst.width; ++x) {
            const f32 u = (dst.width > 1U)
                              ? (static_cast<f32>(x) / static_cast<f32>(dst.width - 1U))
                              : 0.0f;

            const auto sampled = SampleBilinear(src, u, v, isSrgb);
            const usize outIdx = (static_cast<usize>(y) * static_cast<usize>(dst.width) + static_cast<usize>(x)) * 4ULL;

            if (isNormalMap) {
                f32 nx = sampled[0] * 2.0f - 1.0f;
                f32 ny = sampled[1] * 2.0f - 1.0f;
                f32 nz = sampled[2] * 2.0f - 1.0f;
                const f32 len = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (len > 1e-6f) {
                    nx /= len;
                    ny /= len;
                    nz /= len;
                } else {
                    nx = 0.0f;
                    ny = 0.0f;
                    nz = 1.0f;
                }
                dst.pixels[outIdx + 0U] = FloatToUnormByte(nx * 0.5f + 0.5f);
                dst.pixels[outIdx + 1U] = FloatToUnormByte(ny * 0.5f + 0.5f);
                dst.pixels[outIdx + 2U] = FloatToUnormByte(nz * 0.5f + 0.5f);
                dst.pixels[outIdx + 3U] = 255U;
            } else if (isSrgb) {
                dst.pixels[outIdx + 0U] = LinearToSrgbByte(sampled[0]);
                dst.pixels[outIdx + 1U] = LinearToSrgbByte(sampled[1]);
                dst.pixels[outIdx + 2U] = LinearToSrgbByte(sampled[2]);
                dst.pixels[outIdx + 3U] = FloatToUnormByte(sampled[3]);
            } else {
                dst.pixels[outIdx + 0U] = FloatToUnormByte(sampled[0]);
                dst.pixels[outIdx + 1U] = FloatToUnormByte(sampled[1]);
                dst.pixels[outIdx + 2U] = FloatToUnormByte(sampled[2]);
                dst.pixels[outIdx + 3U] = FloatToUnormByte(sampled[3]);
            }
        }
    }
    return dst;
}

ImageData Downsample2x2(const ImageData& src, bool isSrgb, bool isNormalMap) {
    const u32 dstW = std::max(src.width >> 1U, 1U);
    const u32 dstH = std::max(src.height >> 1U, 1U);

    ImageData dst{};
    dst.width    = dstW;
    dst.height   = dstH;
    dst.channels = 4U;
    dst.pixels.resize(static_cast<usize>(dstW) * static_cast<usize>(dstH) * 4ULL);

    for (u32 y = 0U; y < dstH; ++y) {
        const u32 sy0 = std::min(y * 2U, src.height - 1U);
        const u32 sy1 = std::min(sy0 + 1U, src.height - 1U);
        for (u32 x = 0U; x < dstW; ++x) {
            const u32 sx0 = std::min(x * 2U, src.width - 1U);
            const u32 sx1 = std::min(sx0 + 1U, src.width - 1U);

            const std::array<u32, 4> xs{sx0, sx1, sx0, sx1};
            const std::array<u32, 4> ys{sy0, sy0, sy1, sy1};

            f32 acc[4]{0.0f, 0.0f, 0.0f, 0.0f};
            for (usize s = 0U; s < 4U; ++s) {
                const usize idx = (static_cast<usize>(ys[s]) * static_cast<usize>(src.width) +
                                   static_cast<usize>(xs[s])) * 4ULL;
                const u8* p = src.pixels.data() + idx;
                if (isNormalMap) {
                    acc[0] += (static_cast<f32>(p[0]) / 255.0f) * 2.0f - 1.0f;
                    acc[1] += (static_cast<f32>(p[1]) / 255.0f) * 2.0f - 1.0f;
                    acc[2] += (static_cast<f32>(p[2]) / 255.0f) * 2.0f - 1.0f;
                    acc[3] += 1.0f;
                } else if (isSrgb) {
                    acc[0] += SrgbByteToLinear(p[0]);
                    acc[1] += SrgbByteToLinear(p[1]);
                    acc[2] += SrgbByteToLinear(p[2]);
                    acc[3] += static_cast<f32>(p[3]) / 255.0f;
                } else {
                    acc[0] += static_cast<f32>(p[0]) / 255.0f;
                    acc[1] += static_cast<f32>(p[1]) / 255.0f;
                    acc[2] += static_cast<f32>(p[2]) / 255.0f;
                    acc[3] += static_cast<f32>(p[3]) / 255.0f;
                }
            }

            const usize outIdx = (static_cast<usize>(y) * static_cast<usize>(dstW) + static_cast<usize>(x)) * 4ULL;
            if (isNormalMap) {
                f32 nx = acc[0] * 0.25f;
                f32 ny = acc[1] * 0.25f;
                f32 nz = acc[2] * 0.25f;
                const f32 len = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (len > 1e-6f) {
                    nx /= len;
                    ny /= len;
                    nz /= len;
                } else {
                    nx = 0.0f;
                    ny = 0.0f;
                    nz = 1.0f;
                }
                dst.pixels[outIdx + 0U] = FloatToUnormByte(nx * 0.5f + 0.5f);
                dst.pixels[outIdx + 1U] = FloatToUnormByte(ny * 0.5f + 0.5f);
                dst.pixels[outIdx + 2U] = FloatToUnormByte(nz * 0.5f + 0.5f);
                dst.pixels[outIdx + 3U] = 255U;
            } else if (isSrgb) {
                dst.pixels[outIdx + 0U] = LinearToSrgbByte(acc[0] * 0.25f);
                dst.pixels[outIdx + 1U] = LinearToSrgbByte(acc[1] * 0.25f);
                dst.pixels[outIdx + 2U] = LinearToSrgbByte(acc[2] * 0.25f);
                dst.pixels[outIdx + 3U] = FloatToUnormByte(acc[3] * 0.25f);
            } else {
                dst.pixels[outIdx + 0U] = FloatToUnormByte(acc[0] * 0.25f);
                dst.pixels[outIdx + 1U] = FloatToUnormByte(acc[1] * 0.25f);
                dst.pixels[outIdx + 2U] = FloatToUnormByte(acc[2] * 0.25f);
                dst.pixels[outIdx + 3U] = FloatToUnormByte(acc[3] * 0.25f);
            }
        }
    }

    return dst;
}

bool IsSemanticSrgb(TextureSemantic semantic) noexcept {
    return semantic == TextureSemantic::BaseColorSrgb || semantic == TextureSemantic::EmissiveSrgb;
}

void EnsureBc7EncInitialized() noexcept {
    static std::once_flag s_bc7InitFlag{};
    std::call_once(s_bc7InitFlag, []() {
        bc7enc_compress_block_init();
    });
}

bool CompressMipBc7(const ImageData& mip,
                    bool isSrgb,
                    bool fastQuality,
                    std::vector<u8>& outBytes,
                    u32& outRowPitch) {
    EnsureBc7EncInitialized();

    bc7enc_compress_block_params params{};
    bc7enc_compress_block_params_init(&params);
    if (!isSrgb) {
        bc7enc_compress_block_params_init_linear_weights(&params);
    }
    if (fastQuality) {
        params.m_max_partitions = 16U;
        params.m_uber_level     = 0U;
    } else {
        params.m_max_partitions = 32U;
        params.m_uber_level     = 1U;
    }

    const u32 blocksX = (mip.width + 3U) / 4U;
    const u32 blocksY = (mip.height + 3U) / 4U;
    outRowPitch       = blocksX * 16U;
    outBytes.resize(static_cast<usize>(blocksX) * static_cast<usize>(blocksY) * 16ULL);

    u8 blockPixels[16U * 4U]{};
    for (u32 by = 0U; by < blocksY; ++by) {
        for (u32 bx = 0U; bx < blocksX; ++bx) {
            for (u32 py = 0U; py < 4U; ++py) {
                const u32 sy = std::min(by * 4U + py, mip.height - 1U);
                for (u32 px = 0U; px < 4U; ++px) {
                    const u32 sx = std::min(bx * 4U + px, mip.width - 1U);
                    const usize srcIdx = (static_cast<usize>(sy) * static_cast<usize>(mip.width) +
                                          static_cast<usize>(sx)) * 4ULL;
                    const usize dstIdx = (static_cast<usize>(py) * 4ULL + static_cast<usize>(px)) * 4ULL;
                    std::memcpy(blockPixels + dstIdx, mip.pixels.data() + srcIdx, 4U);
                }
            }

            u8* dstBlock = outBytes.data() +
                           (static_cast<usize>(by) * static_cast<usize>(blocksX) + static_cast<usize>(bx)) * 16ULL;
            (void)bc7enc_compress_block(dstBlock, blockPixels, &params);
        }
    }
    return true;
}

bool CompressMipChainAstc(const std::vector<ImageData>& mips,
                          AstcBlockSize blockSize,
                          bool isSrgb,
                          bool fastQuality,
                          std::vector<std::vector<u8>>& outMipPayloads,
                          std::vector<u32>& outRowPitches,
                          std::string* outError) {
    u32 bw = 4U;
    u32 bh = 4U;
    switch (blockSize) {
        case AstcBlockSize::Block4x4: bw = 4U; bh = 4U; break;
        case AstcBlockSize::Block6x6: bw = 6U; bh = 6U; break;
        case AstcBlockSize::Block8x8: bw = 8U; bh = 8U; break;
    }

    const astcenc_profile profile = isSrgb ? ASTCENC_PRF_LDR_SRGB : ASTCENC_PRF_LDR;
    const f32             quality = fastQuality ? ASTCENC_PRE_FAST : ASTCENC_PRE_MEDIUM;
    const unsigned int    flags   = 0U;

    astcenc_config config{};
    const astcenc_error cfgErr = astcenc_config_init(profile, bw, bh, 1U, quality, flags, &config);
    if (cfgErr != ASTCENC_SUCCESS) {
        SetErr(outError, std::string("astcenc_config_init failed: ") + astcenc_get_error_string(cfgErr));
        return false;
    }

    astcenc_context* ctx = nullptr;
    const astcenc_error ctxErr = astcenc_context_alloc(&config, 1U, &ctx, nullptr);
    if (ctxErr != ASTCENC_SUCCESS || ctx == nullptr) {
        SetErr(outError, std::string("astcenc_context_alloc failed: ") + astcenc_get_error_string(ctxErr));
        return false;
    }

    const astcenc_swizzle swizzle{ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A};

    outMipPayloads.resize(mips.size());
    outRowPitches.resize(mips.size());

    bool allOk = true;
    for (usize m = 0U; m < mips.size(); ++m) {
        const ImageData& mip = mips[m];
        const u32 blocksX = (mip.width + bw - 1U) / bw;
        const u32 blocksY = (mip.height + bh - 1U) / bh;
        const usize outBytes = static_cast<usize>(blocksX) * static_cast<usize>(blocksY) * 16ULL;

        outMipPayloads[m].resize(outBytes);
        outRowPitches[m] = blocksX * 16U;

        void* slicePtr = const_cast<u8*>(mip.pixels.data());
        astcenc_image img{};
        img.dim_x      = mip.width;
        img.dim_y      = mip.height;
        img.dim_z      = 1U;
        img.data_type  = ASTCENC_TYPE_U8;
        img.data       = &slicePtr;
        img.row_stride = 0U;

        const astcenc_error compErr = astcenc_compress_image(
            ctx, &img, &swizzle, outMipPayloads[m].data(), outMipPayloads[m].size(), 0U);
        if (compErr != ASTCENC_SUCCESS) {
            SetErr(outError, std::string("astcenc_compress_image failed: ") + astcenc_get_error_string(compErr));
            allOk = false;
            break;
        }
        (void)astcenc_compress_reset(ctx);
    }

    astcenc_context_free(ctx);
    return allOk;
}

} // namespace

ImageData PackOrmTexture(const ImageData* occlusionImage,
                         const ImageData* metallicRoughnessImage,
                         f32 defaultRoughness,
                         f32 defaultMetallic) noexcept {
    try {
        const bool hasOcc = (occlusionImage != nullptr && occlusionImage->IsValid());
        const bool hasMr  = (metallicRoughnessImage != nullptr && metallicRoughnessImage->IsValid());

        u32 width  = 4U;
        u32 height = 4U;
        if (hasOcc && hasMr) {
            width  = std::max(occlusionImage->width, metallicRoughnessImage->width);
            height = std::max(occlusionImage->height, metallicRoughnessImage->height);
        } else if (hasMr) {
            width  = metallicRoughnessImage->width;
            height = metallicRoughnessImage->height;
        } else if (hasOcc) {
            width  = occlusionImage->width;
            height = occlusionImage->height;
        }

        const u8 defRoughByte = FloatToUnormByte(defaultRoughness);
        const u8 defMetalByte = FloatToUnormByte(defaultMetallic);

        ImageData out{};
        out.width    = width;
        out.height   = height;
        out.channels = 4U;
        out.pixels.resize(static_cast<usize>(width) * static_cast<usize>(height) * 4ULL);

        for (u32 y = 0U; y < height; ++y) {
            const f32 v = (height > 1U) ? (static_cast<f32>(y) / static_cast<f32>(height - 1U)) : 0.0f;
            for (u32 x = 0U; x < width; ++x) {
                const f32 u = (width > 1U) ? (static_cast<f32>(x) / static_cast<f32>(width - 1U)) : 0.0f;

                u8 occByte   = 255U;
                u8 roughByte = defRoughByte;
                u8 metalByte = defMetalByte;

                if (hasOcc) {
                    if (occlusionImage->width == width && occlusionImage->height == height) {
                        const usize idx = (static_cast<usize>(y) * static_cast<usize>(width) + static_cast<usize>(x)) * 4ULL;
                        occByte = occlusionImage->pixels[idx + 0U];
                    } else {
                        const auto s = SampleBilinear(*occlusionImage, u, v, false);
                        occByte = FloatToUnormByte(s[0]);
                    }
                }

                if (hasMr) {
                    if (metallicRoughnessImage->width == width && metallicRoughnessImage->height == height) {
                        const usize idx = (static_cast<usize>(y) * static_cast<usize>(width) + static_cast<usize>(x)) * 4ULL;
                        roughByte = metallicRoughnessImage->pixels[idx + 1U];
                        metalByte = metallicRoughnessImage->pixels[idx + 2U];
                    } else {
                        const auto s = SampleBilinear(*metallicRoughnessImage, u, v, false);
                        roughByte = FloatToUnormByte(s[1]);
                        metalByte = FloatToUnormByte(s[2]);
                    }
                }

                const usize outIdx = (static_cast<usize>(y) * static_cast<usize>(width) + static_cast<usize>(x)) * 4ULL;
                out.pixels[outIdx + 0U] = occByte;   // R = Ambient Occlusion
                out.pixels[outIdx + 1U] = roughByte; // G = Roughness
                out.pixels[outIdx + 2U] = metalByte; // B = Metallic
                out.pixels[outIdx + 3U] = 255U;      // A = 255
            }
        }
        return out;
    } catch (...) {
        return ImageData{};
    }
}

std::vector<ImageData> GenerateMipChain(const ImageData& baseImage,
                                        bool isSrgb,
                                        u32 maxDimension,
                                        bool isNormalMap) noexcept {
    try {
        std::vector<ImageData> chain{};
        if (!baseImage.IsValid()) {
            return chain;
        }

        ImageData level0 = baseImage;
        if (maxDimension > 0U && (level0.width > maxDimension || level0.height > maxDimension)) {
            const f32 scale = static_cast<f32>(maxDimension) /
                              static_cast<f32>(std::max(level0.width, level0.height));
            const u32 newW = std::max(1U, static_cast<u32>(std::lround(static_cast<f32>(level0.width) * scale)));
            const u32 newH = std::max(1U, static_cast<u32>(std::lround(static_cast<f32>(level0.height) * scale)));
            level0 = ResizeImageBilinear(level0, newW, newH, isSrgb, isNormalMap);
        }

        chain.push_back(std::move(level0));
        while (chain.size() < static_cast<usize>(kMaxBakedTextureMips)) {
            const ImageData& prev = chain.back();
            if (prev.width <= 1U && prev.height <= 1U) {
                break;
            }
            chain.push_back(Downsample2x2(prev, isSrgb, isNormalMap));
        }
        return chain;
    } catch (...) {
        return {};
    }
}

bool BakeImageToIxTexBlob(const ImageData& image,
                          const TextureBakeOptions& options,
                          std::vector<u8>& outIxTexBlob,
                          std::string* outError) noexcept {
    try {
        outIxTexBlob.clear();
        if (!image.IsValid()) {
            SetErr(outError, "BakeImageToIxTexBlob received invalid input ImageData.");
            return false;
        }

        const bool isSrgb      = IsSemanticSrgb(options.semantic);
        const bool isNormalMap = (options.semantic == TextureSemantic::NormalUnorm);
        const bool isOrmPacked = (options.semantic == TextureSemantic::OrmUnorm);

        std::vector<ImageData> mips = GenerateMipChain(image, isSrgb, options.maxDimension, isNormalMap);
        if (mips.empty()) {
            SetErr(outError, "Failed to generate mip chain for image.");
            return false;
        }
        if (!options.generateMipmaps && mips.size() > 1U) {
            mips.resize(1U);
        }

        const u32 mipCount = static_cast<u32>(mips.size());
        std::vector<std::vector<u8>> encodedMips(mipCount);
        std::vector<u32>             rowPitches(mipCount, 0U);
        IxTexPixelFormat             pixelFormat = IxTexPixelFormat::Unknown;

        if (options.target == BakeTargetProfile::RawRgba8) {
            pixelFormat = isSrgb ? IxTexPixelFormat::RGBA8_SRGB : IxTexPixelFormat::RGBA8_UNORM;
            for (u32 m = 0U; m < mipCount; ++m) {
                encodedMips[m] = mips[m].pixels;
                rowPitches[m]  = mips[m].width * 4U;
            }
        } else if (options.target == BakeTargetProfile::DesktopX64_BC7) {
            pixelFormat = isSrgb ? IxTexPixelFormat::BC7_SRGB : IxTexPixelFormat::BC7_UNORM;
            for (u32 m = 0U; m < mipCount; ++m) {
                if (!CompressMipBc7(mips[m], isSrgb, options.fastQuality, encodedMips[m], rowPitches[m])) {
                    SetErr(outError, "BC7 compression failed.");
                    return false;
                }
            }
        } else if (options.target == BakeTargetProfile::EmbeddedArm64_ASTC) {
            switch (options.astcBlock) {
                case AstcBlockSize::Block4x4:
                    pixelFormat = isSrgb ? IxTexPixelFormat::ASTC_4x4_SRGB : IxTexPixelFormat::ASTC_4x4_UNORM;
                    break;
                case AstcBlockSize::Block6x6:
                    pixelFormat = isSrgb ? IxTexPixelFormat::ASTC_6x6_SRGB : IxTexPixelFormat::ASTC_6x6_UNORM;
                    break;
                case AstcBlockSize::Block8x8:
                    pixelFormat = isSrgb ? IxTexPixelFormat::ASTC_8x8_SRGB : IxTexPixelFormat::ASTC_8x8_UNORM;
                    break;
            }
            if (!CompressMipChainAstc(mips, options.astcBlock, isSrgb, options.fastQuality,
                                      encodedMips, rowPitches, outError)) {
                return false;
            }
        } else {
            SetErr(outError, "Unsupported BakeTargetProfile.");
            return false;
        }

        IxTexFlags flags = IxTexFlags::None;
        if (isSrgb)      flags = flags | IxTexFlags::IsSrgb;
        if (isNormalMap) flags = flags | IxTexFlags::IsNormalMap;
        if (isOrmPacked) flags = flags | IxTexFlags::IsOrmPacked;

        IxTexHeader header{};
        header.magic       = kIxTexMagic;
        header.version     = kIxPakFormatVersion;
        header.width       = mips[0].width;
        header.height      = mips[0].height;
        header.mipCount    = mipCount;
        header.pixelFormat = static_cast<u32>(pixelFormat);
        header.flags       = static_cast<u32>(flags);
        header.reserved    = 0U;

        std::vector<IxTexMipDesc> mipDescs(mipCount);
        u32 cursor = static_cast<u32>(sizeof(IxTexHeader) + static_cast<usize>(mipCount) * sizeof(IxTexMipDesc));
        for (u32 m = 0U; m < mipCount; ++m) {
            cursor = AlignUpU32(cursor, kIxPakDataAlignment);
            mipDescs[m].width      = mips[m].width;
            mipDescs[m].height     = mips[m].height;
            mipDescs[m].dataOffset = cursor;
            mipDescs[m].dataSize   = static_cast<u32>(encodedMips[m].size());
            mipDescs[m].rowPitch   = rowPitches[m];
            mipDescs[m].reserved   = 0U;
            cursor += mipDescs[m].dataSize;
        }

        outIxTexBlob.assign(cursor, 0U);
        std::memcpy(outIxTexBlob.data(), &header, sizeof(IxTexHeader));
        std::memcpy(outIxTexBlob.data() + sizeof(IxTexHeader),
                    mipDescs.data(),
                    static_cast<usize>(mipCount) * sizeof(IxTexMipDesc));

        for (u32 m = 0U; m < mipCount; ++m) {
            if (!encodedMips[m].empty()) {
                std::memcpy(outIxTexBlob.data() + mipDescs[m].dataOffset,
                            encodedMips[m].data(),
                            encodedMips[m].size());
            }
        }

        if (outError != nullptr) {
            outError->clear();
        }
        return true;
    } catch (const std::exception& ex) {
        SetErr(outError, ex.what());
        return false;
    } catch (...) {
        SetErr(outError, "Unknown error in BakeImageToIxTexBlob.");
        return false;
    }
}

} // namespace ixion::tools
