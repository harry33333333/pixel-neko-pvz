/*
 * Pixel Neko OS - PvZ ImageLib Implementation backed by stb_image (MIT)
 * Decodes PNG, JPG, GIF, TGA, BMP directly from PopCap PAK streams into 0xAARRGGBB.
 */

#include "Common.h"
#include "FileSystem.h"
#include "imagelib/ImageLib.h"
#include "paklib/PakInterface.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#define STBI_NO_STDIO
#define STBI_NO_THREAD_LOCALS
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

using namespace ImageLib;

bool ImageLib::gAutoLoadAlpha = true;
bool ImageLib::gIgnoreJPEG2000Alpha = true;

Image::Image() : mWidth(0), mHeight(0) {}
Image::~Image() = default;
int Image::GetWidth() { return mWidth; }
int Image::GetHeight() { return mHeight; }
uint32_t* Image::GetBits() { return mBits.get(); }

static Image* DecodeFromPak(const std::string& path) {
    auto fp = OpenPakFile(path.c_str(), "rb");
    if (!fp) return nullptr;

    p_fseek(fp.get(), 0, SEEK_END);
    long sz = p_ftell(fp.get());
    p_fseek(fp.get(), 0, SEEK_SET);
    if (sz <= 0 || sz > 32 * 1024 * 1024) return nullptr;

    std::vector<uint8_t> raw((size_t)sz);
    if (p_fread(raw.data(), 1, (int)sz, fp.get()) != (size_t)sz) return nullptr;

    int w = 0, h = 0, comp = 0;
    unsigned char* rgba = stbi_load_from_memory(raw.data(), (int)sz, &w, &h, &comp, 4);
    if (!rgba || w <= 0 || h <= 0) {
        if (rgba) stbi_image_free(rgba);
        return nullptr;
    }

    size_t count = (size_t)w * (size_t)h;
    auto* bits = new uint32_t[count + 1];
    for (size_t i = 0; i < count; i++) {
        uint32_t r = rgba[i * 4 + 0];
        uint32_t g = rgba[i * 4 + 1];
        uint32_t b = rgba[i * 4 + 2];
        uint32_t a = rgba[i * 4 + 3];
        bits[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
    stbi_image_free(rgba);

    auto* img = new Image();
    img->mWidth = w;
    img->mHeight = h;
    img->mBits.reset(bits);
    return img;
}

static Image* TryWithExtensions(const std::string& base) {
    static const char* const kExts[] = { "", ".png", ".jpg", ".gif", ".tga", ".bmp" };
    for (const char* ext : kExts) {
        std::string full = base + ext;
        if (Image* img = DecodeFromPak(full)) return img;
    }
    return nullptr;
}

static std::string MakeAlphaName(const std::string& name) {
    size_t slash = name.find_last_of("/\\");
    size_t start = (slash == std::string::npos) ? 0 : (slash + 1);
    std::string prefix = name.substr(0, start);
    std::string leaf = name.substr(start);
    /* Remove extension if present */
    size_t dot = leaf.find_last_of('.');
    if (dot != std::string::npos) leaf = leaf.substr(0, dot);
    return prefix + "_" + leaf;
}

static std::string MakeAlphaSuffixName(const std::string& name) {
    std::string base = name;
    size_t dot = base.find_last_of('.');
    size_t slash = base.find_last_of("/\\");
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
        base = base.substr(0, dot);
    }
    return base + "_";
}

static bool IsOptionalPartnerLogo(const std::string& name) {
    std::string lower = name;
    for (char& c : lower) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return lower.find("partner_logo") != std::string::npos;
}

Image* ImageLib::GetImage(const std::string& theFileName, bool lookForAlphaImage, uint32_t theAlphaComposeColor) {
    if (!gAutoLoadAlpha) lookForAlphaImage = false;

    Image* img = TryWithExtensions(theFileName);
    if (!img) {
        /* Try alpha-only image (used by some PvZ shadow/mask resources) */
        if (lookForAlphaImage) {
            std::unique_ptr<Image> alphaImg(TryWithExtensions(MakeAlphaName(theFileName)));
            if (!alphaImg) alphaImg.reset(TryWithExtensions(MakeAlphaSuffixName(theFileName)));
            if (alphaImg) {
                size_t count = (size_t)alphaImg->mWidth * (size_t)alphaImg->mHeight;
                uint32_t* b = alphaImg->GetBits();
                uint32_t rgb = theAlphaComposeColor & 0x00FFFFFFu;
                for (size_t i = 0; i < count; i++) {
                    uint32_t lum = b[i] & 0xFFu;
                    b[i] = (lum << 24) | rgb;
                }
                return alphaImg.release();
            }
        }
        /* Retail PC main.pak omits optional external properties/partner_logo;
         * TitleScreen defaults DisplayPartnerLogo=false, so synthesize a 1x1
         * transparent placeholder rather than aborting startup. */
        if (IsOptionalPartnerLogo(theFileName)) {
            auto* dummy = new Image();
            dummy->mWidth = 1;
            dummy->mHeight = 1;
            auto* bits = new uint32_t[2];
            bits[0] = 0x00000000u;
            bits[1] = 0x00000000u;
            dummy->mBits.reset(bits);
            return dummy;
        }
        return nullptr;
    }

    if (lookForAlphaImage) {
        std::unique_ptr<Image> alphaImg(TryWithExtensions(MakeAlphaName(theFileName)));
        if (!alphaImg) alphaImg.reset(TryWithExtensions(MakeAlphaSuffixName(theFileName)));
        if (alphaImg && alphaImg->mWidth == img->mWidth && alphaImg->mHeight == img->mHeight) {
            size_t count = (size_t)img->mWidth * (size_t)img->mHeight;
            uint32_t* dst = img->GetBits();
            const uint32_t* ab = alphaImg->GetBits();
            for (size_t i = 0; i < count; i++) {
                uint32_t a = ab[i] & 0xFFu;
                dst[i] = (a << 24) | (dst[i] & 0x00FFFFFFu);
            }
        }
    }
    return img;
}

bool ImageLib::WriteJPEGImage(const std::string&, Image*) { return false; }
bool ImageLib::WritePNGImage(const std::string&, Image*) { return false; }
bool ImageLib::WriteTGAImage(const std::string&, Image*) { return false; }

