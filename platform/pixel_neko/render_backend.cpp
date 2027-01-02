/*
 * Pixel Neko OS - PvZ Software + SSE2 Rendering Backend
 * Replaces GLInterface.cpp + GLImage.cpp + GLRenderer.cpp with zero OpenGL dependency.
 */

#include <SDL3/SDL.h>
extern "C" {
#include <pxe/gfx.h>
}

#include "graphics/GLInterface.h"
#include "graphics/GLImage.h"
#include "graphics/Graphics.h"
#include "graphics/MemoryImage.h"
#include "graphics/TriVertex.h"
#include "SexyAppBase.h"
#include "misc/SexyMatrix.h"
#include "trainer_engine.h"

#include <algorithm>
#include <cstring>

using namespace Sexy;

/* Stub GLRenderer & TextureData (unused in CPU/SSE2 mode) */
GLRenderer::GLRenderer() = default;
bool GLRenderer::Init(int, int) { return true; }
void GLRenderer::Submit() {}
TextureData::TextureData(GLInterface* theInterface)
    : mGLInterface(theInterface), mWidth(0), mHeight(0), mTexVecWidth(0), mTexVecHeight(0),
      mTexPieceWidth(64), mTexPieceHeight(64), mBitsChangedCount(0), mTexMemSize(0),
      mMaxTotalU(1.0f), mMaxTotalV(1.0f), mPixelFormat(PixelFormat_Unknown), mImageFlags(0) {}
TextureData::~TextureData() { ReleaseTextures(); }
void TextureData::ReleaseTextures() { mTextures.clear(); mTexMemSize = 0; }

/* =========================================================================
 * GLImage: Software MemoryImage + SSE2 Fast Path
 * ========================================================================= */
GLImage::GLImage(GLInterface* theGLInterface)
    : MemoryImage(theGLInterface->mApp), mGLInterface(theGLInterface) {}

void GLImage::FillRect(const Rect& theRect, const Color& theColor, int theDrawMode) {
    if (theDrawMode == Graphics::DRAWMODE_NORMAL && mBits != nullptr) {
        int x0 = std::max(0, theRect.mX);
        int y0 = std::max(0, theRect.mY);
        int x1 = std::min(mWidth, theRect.mX + theRect.mWidth);
        int y1 = std::min(mHeight, theRect.mY + theRect.mHeight);
        if (x0 < x1 && y0 < y1) {
            uint32_t argb = ((uint32_t)(theColor.mAlpha & 0xFF) << 24) |
                            ((uint32_t)(theColor.mRed & 0xFF) << 16) |
                            ((uint32_t)(theColor.mGreen & 0xFF) << 8) |
                            (uint32_t)(theColor.mBlue & 0xFF);
            pxe_blit_fill_alpha(mBits.get() + (size_t)y0 * (size_t)mWidth + x0,
                                mWidth * 4, x1 - x0, y1 - y0, argb);
            return;
        }
    }
    MemoryImage::FillRect(theRect, theColor, theDrawMode);
}

void GLImage::DrawLine(double x0, double y0, double x1, double y1, const Color& col, int mode) {
    MemoryImage::DrawLine(x0, y0, x1, y1, col, mode);
}

void GLImage::Blt(Image* theImage, int theX, int theY, const Rect& theSrcRect,
                  const Color& theColor, int theDrawMode, bool linearFilter, ImageFilter theFilter) {
    if (!theImage) return;
    theImage->mDrawn = true;

    /* Fast SSE2 path for 32bpp MemoryImage blits (the majority of PvZ sprites) */
    auto* srcMem = dynamic_cast<MemoryImage*>(theImage);
    if (srcMem && theFilter == ImageFilter::None && mBits != nullptr) {
        uint32_t* srcBits = srcMem->GetBits();
        if (srcBits != nullptr && srcMem->mColorTable == nullptr) {
            srcMem->CommitBits();
            int sx = theSrcRect.mX, sy = theSrcRect.mY;
            int w = theSrcRect.mWidth, h = theSrcRect.mHeight;
            int dx = theX, dy = theY;
            if (dx < 0) { sx -= dx; w += dx; dx = 0; }
            if (dy < 0) { sy -= dy; h += dy; dy = 0; }
            if (sx < 0) { dx -= sx; w += sx; sx = 0; }
            if (sy < 0) { dy -= sy; h += sy; sy = 0; }
            if (dx + w > mWidth)  w = mWidth - dx;
            if (dy + h > mHeight) h = mHeight - dy;
            if (sx + w > srcMem->mWidth)  w = srcMem->mWidth - sx;
            if (sy + h > srcMem->mHeight) h = srcMem->mHeight - sy;
            if (w > 0 && h > 0) {
                uint32_t tint = ((uint32_t)(theColor.mAlpha & 0xFF) << 24) |
                                ((uint32_t)(theColor.mRed & 0xFF) << 16) |
                                ((uint32_t)(theColor.mGreen & 0xFF) << 8) |
                                (uint32_t)(theColor.mBlue & 0xFF);
                uint32_t* dp = mBits.get() + (size_t)dy * (size_t)mWidth + dx;
                const uint32_t* sp = srcBits + (size_t)sy * (size_t)srcMem->mWidth + sx;
                if (theDrawMode == Graphics::DRAWMODE_ADDITIVE) {
                    pxe_blit_additive(dp, mWidth * 4, sp, srcMem->mWidth * 4, w, h, tint);
                } else if (!srcMem->mHasAlpha && !srcMem->mHasTrans && tint == 0xFFFFFFFFu) {
                    pxe_blit_copy(dp, mWidth * 4, sp, srcMem->mWidth * 4, w, h);
                } else {
                    pxe_blit_tint_alpha(dp, mWidth * 4, sp, srcMem->mWidth * 4, w, h, tint);
                }
                return;
            }
            return;
        }
    }

    MemoryImage::Blt(theImage, theX, theY, theSrcRect, theColor, theDrawMode, linearFilter, theFilter);
}

void GLImage::BltF(Image* theImage, float theX, float theY, const Rect& theSrcRect,
                   const Rect& theClipRect, const Color& theColor, int theDrawMode, ImageFilter theFilter) {
    if (!theImage) return;
    theImage->mDrawn = true;
    MemoryImage::BltF(theImage, theX, theY, theSrcRect, theClipRect, theColor, theDrawMode, theFilter);
}

void GLImage::BltRotated(Image* theImage, float theX, float theY, const Rect& theSrcRect,
                         const Rect& theClipRect, const Color& theColor, int theDrawMode,
                         double theRot, float theRotCenterX, float theRotCenterY, ImageFilter theFilter) {
    if (!theImage) return;
    theImage->mDrawn = true;
    MemoryImage::BltRotated(theImage, theX, theY, theSrcRect, theClipRect, theColor,
                            theDrawMode, theRot, theRotCenterX, theRotCenterY, theFilter);
}

void GLImage::StretchBlt(Image* theImage, const Rect& theDestRect, const Rect& theSrcRect,
                         const Rect& theClipRect, const Color& theColor, int theDrawMode,
                         bool fastStretch, ImageFilter theFilter) {
    if (!theImage) return;
    theImage->mDrawn = true;

    auto* srcMem = dynamic_cast<MemoryImage*>(theImage);
    if (srcMem && theFilter == ImageFilter::None && mBits != nullptr &&
        theDestRect.mWidth > 0 && theDestRect.mHeight > 0 &&
        theSrcRect.mWidth > 0 && theSrcRect.mHeight > 0) {
        uint32_t* srcBits = srcMem->GetBits();
        if (srcBits != nullptr && srcMem->mColorTable == nullptr) {
            srcMem->CommitBits();
            int rx0 = std::max({0, theDestRect.mX, theClipRect.mX});
            int ry0 = std::max({0, theDestRect.mY, theClipRect.mY});
            int rx1 = std::min({mWidth, theDestRect.mX + theDestRect.mWidth, theClipRect.mX + theClipRect.mWidth});
            int ry1 = std::min({mHeight, theDestRect.mY + theDestRect.mHeight, theClipRect.mY + theClipRect.mHeight});
            if (rx0 < rx1 && ry0 < ry1) {
                uint32_t tint = ((uint32_t)(theColor.mAlpha & 0xFF) << 24) |
                                ((uint32_t)(theColor.mRed & 0xFF) << 16) |
                                ((uint32_t)(theColor.mGreen & 0xFF) << 8) |
                                (uint32_t)(theColor.mBlue & 0xFF);
                int bmode = (theDrawMode == Graphics::DRAWMODE_ADDITIVE)
                                ? PXE_BLEND_ADDITIVE
                                : ((!srcMem->mHasAlpha && !srcMem->mHasTrans && tint == 0xFFFFFFFFu)
                                       ? PXE_BLEND_COPY
                                       : PXE_BLEND_ALPHA);
                int32_t step_x = (int32_t)(((int64_t)theSrcRect.mWidth << 16) / theDestRect.mWidth);
                int32_t step_y = (int32_t)(((int64_t)theSrcRect.mHeight << 16) / theDestRect.mHeight);
                int32_t m[6] = {
                    step_x, 0, (theSrcRect.mX << 16) - theDestRect.mX * step_x,
                    0, step_y, (theSrcRect.mY << 16) - theDestRect.mY * step_y
                };
                int full_src = (theSrcRect.mX == 0 && theSrcRect.mY == 0 &&
                                theSrcRect.mWidth == srcMem->mWidth && theSrcRect.mHeight == srcMem->mHeight);
                int bilinear = (!fastStretch && full_src) ? 1 : 0;
                pxe_blit_transform(mBits.get(), rx0, ry0, rx1 - rx0, ry1 - ry0,
                                   mWidth, mWidth, mHeight,
                                   srcBits, srcMem->mWidth, srcMem->mHeight, srcMem->mWidth,
                                   m, tint, bmode, bilinear);
            }
            return;
        }
    }

    MemoryImage::StretchBlt(theImage, theDestRect, theSrcRect, theClipRect, theColor,
                            theDrawMode, fastStretch, theFilter);
}

void GLImage::BltMatrix(Image* theImage, float x, float y, const SexyMatrix3& theMatrix,
                        const Rect* theClipRect, const Color& theColor, int theDrawMode,
                        const Rect& theSrcRect, bool blend, ImageFilter theFilter) {
    if (!theImage) return;
    theImage->mDrawn = true;
    MemoryImage::BltMatrix(theImage, x, y, theMatrix, theClipRect, theColor,
                           theDrawMode, theSrcRect, blend, theFilter);
}

void GLImage::BltTrianglesTex(Image* theTexture, const TriVertex theVertices[][3],
                              int theNumTriangles, const Rect& theClipRect,
                              const Color& theColor, int theDrawMode,
                              float tx, float ty, bool blend, ImageFilter theFilter) {
    if (!theTexture || theNumTriangles <= 0) return;
    theTexture->mDrawn = true;
    MemoryImage::BltTrianglesTex(theTexture, theVertices, theNumTriangles, theClipRect,
                                 theColor, theDrawMode, tx, ty, blend, theFilter);
}

void GLImage::BltTrianglesTexMixed(Image* theTexture, const TriVertex theVertices[][3],
                                   int theNumTriangles, const Rect& theClipRect,
                                   const Color& theColor, const uint8_t* theDrawModes,
                                   float tx, float ty, bool blend, ImageFilter theFilter) {
    if (!theTexture || theNumTriangles <= 0) return;
    theTexture->mDrawn = true;
    int start = 0;
    while (start < theNumTriangles) {
        int mode = theDrawModes ? (int)theDrawModes[start] : Graphics::DRAWMODE_NORMAL;
        int end = start + 1;
        while (end < theNumTriangles &&
               (theDrawModes ? (int)theDrawModes[end] : Graphics::DRAWMODE_NORMAL) == mode) {
            end++;
        }
        MemoryImage::BltTrianglesTex(theTexture, theVertices + start, end - start,
                                     theClipRect, theColor, mode, tx, ty, blend, theFilter);
        start = end;
    }
}

bool GLImage::CanMixBlendModes() {
    return true;
}

void GLImage::BltMirror(Image* theImage, int theX, int theY, const Rect& theSrcRect,
                        const Color& theColor, int theDrawMode, bool linearFilter, ImageFilter theFilter) {
    if (!theImage) return;
    theImage->mDrawn = true;
    MemoryImage::BltMirror(theImage, theX, theY, theSrcRect, theColor, theDrawMode, linearFilter, theFilter);
}

void GLImage::StretchBltMirror(Image* theImage, const Rect& theDestRectOrig, const Rect& theSrcRect,
                               const Rect& theClipRect, const Color& theColor, int theDrawMode,
                               bool fastStretch, ImageFilter theFilter) {
    if (!theImage) return;
    theImage->mDrawn = true;

    auto* srcMem = dynamic_cast<MemoryImage*>(theImage);
    if (srcMem && theFilter == ImageFilter::None && mBits != nullptr &&
        theDestRectOrig.mWidth > 0 && theDestRectOrig.mHeight > 0 &&
        theSrcRect.mWidth > 0 && theSrcRect.mHeight > 0) {
        uint32_t* srcBits = srcMem->GetBits();
        if (srcBits != nullptr && srcMem->mColorTable == nullptr) {
            srcMem->CommitBits();
            int rx0 = std::max({0, theDestRectOrig.mX, theClipRect.mX});
            int ry0 = std::max({0, theDestRectOrig.mY, theClipRect.mY});
            int rx1 = std::min({mWidth, theDestRectOrig.mX + theDestRectOrig.mWidth, theClipRect.mX + theClipRect.mWidth});
            int ry1 = std::min({mHeight, theDestRectOrig.mY + theDestRectOrig.mHeight, theClipRect.mY + theClipRect.mHeight});
            if (rx0 < rx1 && ry0 < ry1) {
                uint32_t tint = ((uint32_t)(theColor.mAlpha & 0xFF) << 24) |
                                ((uint32_t)(theColor.mRed & 0xFF) << 16) |
                                ((uint32_t)(theColor.mGreen & 0xFF) << 8) |
                                (uint32_t)(theColor.mBlue & 0xFF);
                int bmode = (theDrawMode == Graphics::DRAWMODE_ADDITIVE)
                                ? PXE_BLEND_ADDITIVE
                                : ((!srcMem->mHasAlpha && !srcMem->mHasTrans && tint == 0xFFFFFFFFu)
                                       ? PXE_BLEND_COPY
                                       : PXE_BLEND_ALPHA);
                int32_t step_x = (int32_t)(((int64_t)theSrcRect.mWidth << 16) / theDestRectOrig.mWidth);
                int32_t step_y = (int32_t)(((int64_t)theSrcRect.mHeight << 16) / theDestRectOrig.mHeight);
                int32_t m[6] = {
                    -step_x, 0, ((theSrcRect.mX + theSrcRect.mWidth) << 16) - 1 + theDestRectOrig.mX * step_x,
                    0, step_y, (theSrcRect.mY << 16) - theDestRectOrig.mY * step_y
                };
                pxe_blit_transform(mBits.get(), rx0, ry0, rx1 - rx0, ry1 - ry0,
                                   mWidth, mWidth, mHeight,
                                   srcBits, srcMem->mWidth, srcMem->mHeight, srcMem->mWidth,
                                   m, tint, bmode, 0);
            }
            return;
        }
    }

    MemoryImage::StretchBltMirror(theImage, theDestRectOrig, theSrcRect, theClipRect,
                                  theColor, theDrawMode, fastStretch, theFilter);
}

/* =========================================================================
 * GLInterface: Manages 800x600 Software Screen Target & Presentation
 * ========================================================================= */
GLInterface::GLInterface(SexyAppBase* theApp)
    : mApp(theApp), mWidth(theApp->mWidth), mHeight(theApp->mHeight),
      mDisplayWidth(theApp->mWidth), mDisplayHeight(theApp->mHeight),
      mPresentationRect(0, 0, theApp->mWidth, theApp->mHeight),
      mNextCursorX(0), mNextCursorY(0), mCursorX(0), mCursorY(0) {}

GLInterface::~GLInterface() = default;

GLImage* GLInterface::GetScreenImage() {
    return mScreenImage.get();
}

void GLInterface::UpdateViewport() {
    int winW = mWidth, winH = mHeight;
    if (mApp && mApp->mWindow) {
        SDL_GetWindowSize(mApp->mWindow.get(), &winW, &winH);
    }
    if (winW <= 0) winW = mWidth;
    if (winH <= 0) winH = mHeight;
    mDisplayWidth = winW;
    mDisplayHeight = winH;

    int outW = winW;
    int outH = (winW * mHeight) / (mWidth > 0 ? mWidth : 800);
    if (outH > winH) {
        outH = winH;
        outW = (winH * mWidth) / (mHeight > 0 ? mHeight : 600);
    }
    int ox = (winW - outW) / 2;
    int oy = (winH - outH) / 2;
    mPresentationRect = Rect(ox, oy, outW, outH);
}

bool GLInterface::Init() {
    mWidth = mApp->mWidth;
    mHeight = mApp->mHeight;
    mScreenImage.reset(new GLImage(this));
    mScreenImage->Create(mWidth, mHeight);
    mScreenImage->mHasAlpha = false;
    mMaxTextureSize = 2048;
    mSupportedPixelFormats = PixelFormat_A8R8G8B8;
    UpdateViewport();
    return true;
}

bool GLInterface::Redraw(Rect*) {
    if (!mApp || !mApp->mWindow || !mScreenImage) return false;
    uint32_t* bits = mScreenImage->GetBits();
    if (!bits) return false;

    /* Draw trainer toast overlay (if active) before swapping to screen */
    PvzNeko::TrainerDrawToastARGB32(bits, mWidth, mHeight);

    SDL_PXE_PresentARGB32(mApp->mWindow.get(), bits, mWidth, mHeight, mWidth);
    return true;
}

void GLInterface::SetVideoOnlyDraw(bool) {}
void GLInterface::SetCursorPos(int x, int y) { mCursorX = x; mCursorY = y; }
void GLInterface::Remove3DData(MemoryImage*) {}
bool GLInterface::PreDraw() { return true; }
void GLInterface::Flush() {}
bool GLInterface::CreateImageTexture(MemoryImage*) { return true; }
bool GLInterface::RecoverBits(MemoryImage*) { return true; }
void GLInterface::SetDrawMode(int) {}

void GLInterface::Blt(Image* img, float x, float y, const Rect& sr, const Color& c, int m, bool lf, ImageFilter f) {
    if (mScreenImage) mScreenImage->Blt(img, (int)x, (int)y, sr, c, m, lf, f);
}
void GLInterface::BltClipF(Image* img, float x, float y, const Rect& sr, const Rect* cr, const Color& c, int m, bool, ImageFilter f) {
    if (mScreenImage) mScreenImage->BltF(img, x, y, sr, cr ? *cr : Rect(0, 0, mWidth, mHeight), c, m, f);
}
void GLInterface::BltMirror(Image* img, float x, float y, const Rect& sr, const Color& c, int m, bool lf, ImageFilter f) {
    if (mScreenImage) mScreenImage->BltMirror(img, (int)x, (int)y, sr, c, m, lf, f);
}
void GLInterface::StretchBlt(Image* img, const Rect& dr, const Rect& sr, const Rect* cr, const Color& c, int m, bool fs, bool mir, ImageFilter f) {
    if (!mScreenImage) return;
    Rect clip = cr ? *cr : Rect(0, 0, mWidth, mHeight);
    if (mir) mScreenImage->StretchBltMirror(img, dr, sr, clip, c, m, fs, f);
    else     mScreenImage->StretchBlt(img, dr, sr, clip, c, m, fs, f);
}
void GLInterface::BltRotated(Image* img, float x, float y, const Rect* cr, const Color& c, int m, double rot, float rcx, float rcy, const Rect& sr, ImageFilter f) {
    if (mScreenImage) mScreenImage->BltRotated(img, x, y, sr, cr ? *cr : Rect(0, 0, mWidth, mHeight), c, m, rot, rcx, rcy, f);
}
void GLInterface::BltTransformed(Image* img, const Rect* cr, const Color& c, int m, const Rect& sr, const SexyMatrix3& tr, bool lf, float x, float y, bool, ImageFilter f) {
    if (mScreenImage) mScreenImage->BltMatrix(img, x, y, tr, cr, c, m, sr, lf, f);
}
void GLInterface::DrawLine(double x0, double y0, double x1, double y1, const Color& c, int m) {
    if (mScreenImage) mScreenImage->DrawLine(x0, y0, x1, y1, c, m);
}
void GLInterface::FillRect(const Rect& r, const Color& c, int m) {
    if (mScreenImage) mScreenImage->FillRect(r, c, m);
}
void GLInterface::DrawTrianglesTex(const TriVertex v[][3], int n, const Color& c, int m, Image* tex, float tx, float ty, bool b, ImageFilter f) {
    if (mScreenImage) mScreenImage->BltTrianglesTex(tex, v, n, Rect(0, 0, mWidth, mHeight), c, m, tx, ty, b, f);
}
void GLInterface::DrawTrianglesTexMixed(const TriVertex v[][3], int n, const Color& c, Image* tex, const uint8_t* dm, float tx, float ty, bool b, ImageFilter f) {
    if (mScreenImage) mScreenImage->BltTrianglesTexMixed(tex, v, n, Rect(0, 0, mWidth, mHeight), c, dm, tx, ty, b, f);
}
