/*
*  This file is part of openauto project.
*  Copyright (C) 2018 f1x.studio (Michal Szwaj)
*
*  openauto is free software: you can redistribute it and/or modify
*  it under the terms of the GNU General Public License as published by
*  the Free Software Foundation; either version 3 of the License, or
*  (at your option) any later version.

*  openauto is distributed in the hope that it will be useful,
*  but WITHOUT ANY WARRANTY; without even the implied warranty of
*  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
*  GNU General Public License for more details.
*
*  You should have received a copy of the GNU General Public License
*  along with openauto. If not, see <http://www.gnu.org/licenses/>.
*/

/*
 * FFmpegDrmVideoOutput.cpp
 *
 * Implementation of ultra-low latency video output using FFmpeg with
 * DRM hardware acceleration and DRM/KMS direct display output.
 *
 * This backend is optimized for Rockchip RK3229 (jock's Armbian build)
 * using the DRM hwaccel framework with drm_prime output.
 *
 * IMPORTANT: On RK3229 with jock's FFmpeg build:
 * - Supported hwdevice types: vdpau, vaapi, drm, opencl, vulkan
 * - The "-hwaccel v4l2m2m" flag is NOT recognized
 * - AV_CODEC_ID_H264 always resolves to the CPU "h264" decoder, which cannot
 *   use a DRM hwdevice. The hardware path requires selecting "h264_v4l2request"
 *   by name - that is the decoder Jock's patch adds.
 * - v4l2_request probe errors during init are BENIGN
 *
 * Pipeline Architecture:
 * ┌──────────────┐    ┌────────────────────┐    ┌─────────────────┐
 * │ H.264 NALUs  │───>│ FFmpeg h264 decoder│───>│ DRM Prime Output│
 * │ (Android Auto)│    │ (DRM hwaccel)      │    │ (zero-copy KMS) │
 * └──────────────┘    └────────────────────┘    └─────────────────┘
 *
 * Key Optimizations for Low Latency:
 * 1. No frame buffering - decode and display immediately
 * 2. Zero-copy via DRM Prime (DMABUF from decoder to display)
 * 3. Direct KMS atomic modesetting for minimal display latency
 * 4. Decoder configured for low-latency operation
 *
 * Requirements:
 * - FFmpeg with DRM hwaccel support (jock's Armbian FFmpeg packages)
 * - Kernel with rkvdec decoder support
 * - libdrm for KMS display
 *
 * Tested: 248 FPS (4.18x speed) on 720p60 H.264 stream
 */

#ifdef USE_FFMPEG_DRM

// FFmpeg includes
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_drm.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

// DRM/KMS includes
#include <drm_fourcc.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <dirent.h>

// Signal handling for clean shutdown
#include <atomic>
#include <signal.h>

// Standard library
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <cstdlib>

// OpenAuto includes
#include <aasdk/Common/Data.hpp>
#include <f1x/openauto/Common/Log.hpp>
#include <f1x/openauto/autoapp/Common/FrameCounter.hpp>
#include <f1x/openauto/autoapp/Projection/FFmpegDrmVideoOutput.hpp>

// ============================================================================
// Rockchip VOP Hardware Constants
// ============================================================================
// The RK3229 VOP (Video Output Processor) requires specific stride alignments
// for DMA transfers. 64-byte alignment ensures optimal performance and
// prevents visual artifacts on some display modes.
constexpr size_t RK_VOP_STRIDE_ALIGNMENT = 64;

// Helper to align stride to Rockchip VOP requirements
inline uint32_t alignStride(uint32_t width, uint32_t bytesPerPixel)
{
  uint32_t stride = width * bytesPerPixel;
  return (stride + RK_VOP_STRIDE_ALIGNMENT - 1) &
         ~(RK_VOP_STRIDE_ALIGNMENT - 1);
}

namespace
{
// Closes every GEM handle in the array and resets it. A DRM PRIME frame may be
// backed by several objects (one DMA-BUF each), so closing only the first one
// leaks the rest until the process exits.
void closeGemHandles(int drmFd, uint32_t (&handles)[4], int &count)
{
  if (drmFd >= 0)
  {
    for (int i = 0; i < count && i < 4; ++i)
    {
      if (handles[i] == 0)
        continue;

      struct drm_gem_close closeReq = {};
      closeReq.handle = handles[i];
      ioctl(drmFd, DRM_IOCTL_GEM_CLOSE, &closeReq);
    }
  }

  for (int i = 0; i < 4; ++i)
    handles[i] = 0;
  count = 0;
}

// True when the decoder can hand us zero-copy DMA-BUFs.
//
// DRM_PRIME is advertised through AVCodecHWConfig, not through codec->pix_fmts:
// pix_fmts lists the formats a decoder produces *by itself*, while the DRM
// surface arrives from a hwaccel. Checking pix_fmts therefore reports every
// hwaccel-capable decoder as software-only.
//
// On Jock's FFmpeg 5.1.8 build there is no "h264_v4l2request" decoder at all -
// the v4l2-request/RKVDec path is reached through the plain "h264" decoder,
// whose DRM hw config activates once a DRM hw_device_ctx is attached.
bool codecCanOutputDrmPrime(const AVCodec *codec)
{
  if (codec == nullptr)
    return false;

  for (int i = 0;; ++i)
  {
    const AVCodecHWConfig *config = avcodec_get_hw_config(codec, i);
    if (config == nullptr)
      break;

    if (config->pix_fmt == AV_PIX_FMT_DRM_PRIME)
      return true;
  }

  return false;
}

// Set by get_format_callback() when FFmpeg actually negotiates a hardware frame.
std::atomic<bool> g_drmPrimeSelected{false};
} // namespace

namespace f1x
{
  namespace openauto
  {
    namespace autoapp
    {
      namespace projection
      {
        // ============================================================================
        // Signal Handler for Clean Shutdown
        // ============================================================================
        // Atomic instance pointer for signal handler access (thread-safe)
        static std::atomic<FFmpegDrmVideoOutput *> g_instance{nullptr};
        static std::atomic<bool> g_signalReceived{false};

        static void signalHandler(int signum)
        {
          if (g_signalReceived.exchange(true))
          {
            // Already handling signal, prevent re-entry
            return;
          }

          OPENAUTO_LOG(warning)
              << "[FFmpegDrmVideoOutput] Received signal " << signum
              << ", performing emergency cleanup to prevent CMA leaks";

          FFmpegDrmVideoOutput *instance = g_instance.load(std::memory_order_acquire);
          if (instance)
          {
            // Perform emergency cleanup of DRM resources
            // This prevents CMA memory leaks during phone replugs
            instance->emergencyCleanup();
          }

          // Re-raise signal for default handling (process termination)
          signal(signum, SIG_DFL);
          raise(signum);
        }

        // ============================================================================
        // get_format callback - Negotiate hardware pixel format with FFmpeg
        // ============================================================================
        // This callback is called by FFmpeg when it needs to select a pixel format.
        // We prefer DRM_PRIME for zero-copy hardware acceleration, with fallback
        // to software formats if hardware acceleration isn't available.

        static enum AVPixelFormat
        get_format_callback(AVCodecContext *ctx, const enum AVPixelFormat *pix_fmts)
        {
          // First pass: look for DRM_PRIME (hardware accelerated zero-copy)
          for (const enum AVPixelFormat *p = pix_fmts; *p != AV_PIX_FMT_NONE; p++)
          {
            if (*p == AV_PIX_FMT_DRM_PRIME)
            {
              g_drmPrimeSelected.store(true);
              OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] get_format: Selected "
                                    "DRM_PRIME (hardware accelerated)";
              return AV_PIX_FMT_DRM_PRIME;
            }
          }

          g_drmPrimeSelected.store(false);
          OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] get_format: DRM_PRIME not "
                                   "available, falling back to software";

          for (const enum AVPixelFormat *p = pix_fmts; *p != AV_PIX_FMT_NONE; p++)
          {
            const char *name = av_get_pix_fmt_name(*p);
            OPENAUTO_LOG(info)
                << "[FFmpegDrmVideoOutput] get_format: Available format: "
                << (name ? name : "unknown");
          }

          // Prefer a real software format. Picking a different hwaccel format
          // (e.g. VAAPI) would produce frames displaySoftwareFrame() cannot read.
          for (const enum AVPixelFormat *p = pix_fmts; *p != AV_PIX_FMT_NONE; p++)
          {
            const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(*p);
            if (desc != nullptr && !(desc->flags & AV_PIX_FMT_FLAG_HWACCEL))
              return *p;
          }

          return (*pix_fmts == AV_PIX_FMT_NONE) ? AV_PIX_FMT_YUV420P : pix_fmts[0];
        }

        // Static member definitions for DRM cursor (plane-based, not legacy cursor API)
        int *FFmpegDrmVideoOutput::cursorDrmFdPtr_ = nullptr;
        uint32_t FFmpegDrmVideoOutput::cursorCrtcId_ = 0;
        uint32_t FFmpegDrmVideoOutput::cursorPlaneId_ = 0; // Set dynamically during init
        uint32_t FFmpegDrmVideoOutput::cursorBufferHandle_ = 0;
        uint32_t FFmpegDrmVideoOutput::cursorFbId_ = 0;
        int FFmpegDrmVideoOutput::cursorX_ = 0;
        int FFmpegDrmVideoOutput::cursorY_ = 0;
        int FFmpegDrmVideoOutput::cursorWidth_ = 64;
        int FFmpegDrmVideoOutput::cursorHeight_ = 64;
        bool FFmpegDrmVideoOutput::cursorInitialized_ = false;
        bool FFmpegDrmVideoOutput::cursorVisible_ = false;
        bool FFmpegDrmVideoOutput::cursorEnabled_ =
            false; // Set from configuration in init()
        std::mutex FFmpegDrmVideoOutput::cursorMutex_;

        // ============================================================================
        // Constructor
        // ============================================================================

        FFmpegDrmVideoOutput::FFmpegDrmVideoOutput(
            configuration::IConfiguration::Pointer configuration)
            : VideoOutput(std::move(configuration)), isActive_(false), frameCount_(0),
              droppedFrames_(0), codec_(nullptr), codecCtx_(nullptr), parser_(nullptr),
              packet_(nullptr), frame_(nullptr), hwDeviceCtx_(nullptr),
              displayedFrame_(nullptr), previousDisplayedFrame_(nullptr),
              swsCtx_(nullptr), swDumbHandle_(0), swDumbFbId_(0), swDumbMap_(nullptr),
              swDumbSize_(0), swDumbPitch_(0), swFrameWidth_(0), swFrameHeight_(0),
              swFrameFormat_(-1), drmFd_(-1), ownsDrmFd_(false), drmMaster_(false),
              connectorId_(0), crtcId_(0),
              planeId_(0), drmInitialized_(false), usingHwAccel_(false),
              currentFbId_(0), previousFbId_(0), currentHandles_{},
              currentHandleCount_(0), previousHandles_{}, previousHandleCount_(0),
              planePropFbId_(0), planePropCrtcId_(0), planePropCrtcX_(0),
              planePropCrtcY_(0), planePropCrtcW_(0), planePropCrtcH_(0),
              planePropSrcX_(0), planePropSrcY_(0), planePropSrcW_(0),
              planePropSrcH_(0), atomicSupported_(false)
        {
          memset(&mode_, 0, sizeof(mode_));

          // Install signal handlers for clean shutdown
          // This prevents CMA memory leaks during phone replugs
          g_instance.store(this, std::memory_order_release);
          g_signalReceived.store(false);
          signal(SIGINT, signalHandler);
          signal(SIGTERM, signalHandler);

          OPENAUTO_LOG(info)
              << "[FFmpegDrmVideoOutput] Constructor - DRM hwaccel + drmprime backend";
          OPENAUTO_LOG(info)
              << "[FFmpegDrmVideoOutput] Signal handlers installed for SIGINT/SIGTERM";
        }

        // ============================================================================
        // Destructor
        // ============================================================================

        FFmpegDrmVideoOutput::~FFmpegDrmVideoOutput()
        {
          OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Destructor called";

          // Uninstall signal handlers
          signal(SIGINT, SIG_DFL);
          signal(SIGTERM, SIG_DFL);
          g_instance.store(nullptr, std::memory_order_release);

          stop();
        }

        // ============================================================================
        // emergencyCleanup() - Signal-safe cleanup for CMA leak prevention
        // ============================================================================

        void FFmpegDrmVideoOutput::emergencyCleanup()
        {
          // Runs inside a signal handler, so only async-signal-safe operations
          // are allowed: raw ioctl()/libdrm call wrappers and plain stores.
          // av_frame_free() and OPENAUTO_LOG() both take locks and would
          // deadlock if the signal interrupted the thread that already held the
          // logging mutex - which turns Ctrl-C into a hang.

          if (drmFd_ < 0)
            return;

          // Take the video plane off screen so the framebuffer objects can go.
          if (planeId_ != 0)
          {
            drmModeSetPlane(drmFd_, planeId_, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
          }

          if (currentFbId_ != 0)
          {
            drmModeRmFB(drmFd_, currentFbId_);
            currentFbId_ = 0;
          }

          if (previousFbId_ != 0)
          {
            drmModeRmFB(drmFd_, previousFbId_);
            previousFbId_ = 0;
          }

          closeGemHandles(drmFd_, currentHandles_, currentHandleCount_);
          closeGemHandles(drmFd_, previousHandles_, previousHandleCount_);

          // The AVFrames are deliberately left alone. They are owned by the
          // decoder and the kernel reclaims every DMA-BUF when the process
          // exits, which the handler guarantees by re-raising the signal.
        }

        // ============================================================================
        // open() - Initialize FFmpeg and DRM
        // ============================================================================

        bool FFmpegDrmVideoOutput::open()
        {
          std::lock_guard<decltype(mutex_)> lock(mutex_);

          OPENAUTO_LOG(info)
              << "[FFmpegDrmVideoOutput] open() - Initializing FFmpeg + DRM pipeline";

          // Android Auto may send ChannelOpenRequest again without a Stop in
          // between. Re-initialising on top of live resources would leak the DRM
          // fd and the codec context, so tear the old pipeline down first.
          // (stop() cannot be used here: it takes mutex_, which we already hold.)
          if (codecCtx_ != nullptr || drmFd_ >= 0)
          {
            OPENAUTO_LOG(warning)
                << "[FFmpegDrmVideoOutput] open() called while already open - "
                   "releasing previous pipeline";
            cleanupDecoder();
            cleanupCursor();
            cleanupDrm();
          }

          // Step 1: Initialize the DRM display first (needed for hardware context)
          if (!initDrmDisplay())
          {
            OPENAUTO_LOG(error)
                << "[FFmpegDrmVideoOutput] Failed to initialize DRM display";
            cleanupDrm();
            return false;
          }

          // Step 2: Initialize FFmpeg decoder with DRM hwaccel
          if (!initDecoder())
          {
            OPENAUTO_LOG(error)
                << "[FFmpegDrmVideoOutput] Failed to initialize FFmpeg decoder";
            cleanupDecoder();
            cleanupDrm();
            return false;
          }

          OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Pipeline created successfully";
          return true;
        }

        // ============================================================================
        // initDecoder() - Initialize FFmpeg with DRM hardware acceleration
        // ============================================================================

        bool FFmpegDrmVideoOutput::initDecoder()
        {
          OPENAUTO_LOG(info)
              << "[FFmpegDrmVideoOutput] Initializing FFmpeg decoder with DRM hwaccel";

          // Get video dimensions
          int width = getVideoWidth();
          int height = getVideoHeight();
          OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Video dimensions: " << width
                             << "x" << height;

          // Decoder selection is the single most important block in this file.
          //
          // avcodec_find_decoder(AV_CODEC_ID_H264) always returns the CPU "h264"
          // decoder. That decoder has no DRM hwaccel, so get_format_callback()
          // is never offered AV_PIX_FMT_DRM_PRIME and every frame takes the
          // software path - while the logs still claim hardware acceleration.
          // The v4l2-request decoder ("h264_v4l2request") is the one Jock's
          // patched build adds, and the only one that emits DRM PRIME frames.
          static const char *const kDecoderCandidates[] = {
              "h264_v4l2request", // v4l2-request / rkvdec, zero-copy output
              "h264",             // software fallback, always present
              nullptr};

          // Create the DRM hwdevice once. Decoders that cannot use it ignore it.
          {
            const char *drmDevices[] = {"/dev/dri/renderD128", "/dev/dri/card0",
                                        nullptr};
            for (int i = 0; drmDevices[i] != nullptr && hwDeviceCtx_ == nullptr; i++)
            {
              int ret = av_hwdevice_ctx_create(&hwDeviceCtx_, AV_HWDEVICE_TYPE_DRM,
                                               drmDevices[i], nullptr, 0);
              if (ret >= 0)
              {
                OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] DRM hardware device "
                                      "context created: " << drmDevices[i];
              }
              else
              {
                hwDeviceCtx_ = nullptr;
              }
            }

            if (hwDeviceCtx_ == nullptr)
            {
              OPENAUTO_LOG(warning)
                  << "[FFmpegDrmVideoOutput] Failed to create DRM HW device context, "
                     "software decoding only";
            }
          }

          g_drmPrimeSelected.store(false);

          // Try the v4l2-request decoder first, then the generic one. A decoder
          // that fails to open (no /dev/video*, kernel without the request API)
          // must not take the whole pipeline down with it.
          //
          // On FFmpeg 5.1.8 (Jock's build) only "h264" exists, and it is the
          // correct choice: its DRM hw config routes decoding through the
          // v4l2-request hwaccel (RKVDec). "h264_v4l2request" is kept first so
          // newer builds that do ship that decoder still get a direct hit.
          for (int attempt = 0; kDecoderCandidates[attempt] != nullptr; ++attempt)
          {
            const AVCodec *candidate =
                avcodec_find_decoder_by_name(kDecoderCandidates[attempt]);
            if (candidate == nullptr)
            {
              OPENAUTO_LOG(debug)
                  << "[FFmpegDrmVideoOutput] Decoder not in this FFmpeg build, "
                     "trying next: " << kDecoderCandidates[attempt];
              continue;
            }

            AVCodecContext *ctx = avcodec_alloc_context3(candidate);
            if (ctx == nullptr)
            {
              OPENAUTO_LOG(error)
                  << "[FFmpegDrmVideoOutput] Failed to allocate codec context";
              return false;
            }

            // Set codec parameters for low latency
            ctx->width = width;
            ctx->height = height;
            ctx->thread_count = 1;                 // Single-threaded: lowest latency
            ctx->thread_type = 0;                  // Disable threading
            ctx->flags |= AV_CODEC_FLAG_LOW_DELAY; // Low delay mode
            ctx->flags2 |= AV_CODEC_FLAG2_FAST;    // Fast decoding

            // Error resilience for VPU driver negotiation: the RK3229 driver can
            // fail initial buffer allocation (ENOBUFS) while probing.
            ctx->error_concealment = FF_EC_GUESS_MVS | FF_EC_DEBLOCK;
            ctx->err_recognition = AV_EF_IGNORE_ERR;

            // Must be set before avcodec_open2() on the same thread.
            ctx->get_format = get_format_callback;

            const bool drmCapable = codecCanOutputDrmPrime(candidate);
            if (hwDeviceCtx_ != nullptr)
            {
              ctx->hw_device_ctx = av_buffer_ref(hwDeviceCtx_);
            }

            int ret = avcodec_open2(ctx, candidate, nullptr);
            if (ret < 0)
            {
              char errBuf[256];
              av_strerror(ret, errBuf, sizeof(errBuf));
              OPENAUTO_LOG(warning)
                  << "[FFmpegDrmVideoOutput] Decoder " << candidate->name
                  << " failed to open: " << errBuf;
              avcodec_free_context(&ctx);
              continue;
            }

            codec_ = candidate;
            codecCtx_ = ctx;
            usingHwAccel_ = drmCapable;
            OPENAUTO_LOG(info)
                << "[FFmpegDrmVideoOutput] Using decoder: " << candidate->name
                << (drmCapable ? " (DRM PRIME / hardware)" : " (software)");
            break;
          }

          if (codecCtx_ == nullptr)
          {
            OPENAUTO_LOG(error) << "[FFmpegDrmVideoOutput] No usable H.264 decoder";
            return false;
          }

          // Create H.264 parser for NAL unit framing
          parser_ = av_parser_init(AV_CODEC_ID_H264);
          if (!parser_)
          {
            OPENAUTO_LOG(error)
                << "[FFmpegDrmVideoOutput] Failed to initialize H.264 parser";
            return false;
          }
          // Configure parser for low latency
          parser_->flags |= PARSER_FLAG_COMPLETE_FRAMES;

          // Allocate packet and frame
          packet_ = av_packet_alloc();
          frame_ = av_frame_alloc();
          if (!packet_ || !frame_)
          {
            OPENAUTO_LOG(error)
                << "[FFmpegDrmVideoOutput] Failed to allocate packet/frame";
            return false;
          }

          // CRITICAL: Protect against NULL pointers in logging
          const char *codecName = (codec_ && codec_->name) ? codec_->name : "unknown";
          const char *pixFmtName = av_get_pix_fmt_name(codecCtx_->pix_fmt);
          if (!pixFmtName)
            pixFmtName = "unknown";

          OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Decoder initialized: "
                             << codecName << ", pixel format: " << pixFmtName
                             << ", hardware path: "
                             << (usingHwAccel_ ? "DRM PRIME" : "software");
          return true;
        }

        // ============================================================================
        // initDrmDisplay() - Initialize DRM/KMS for direct display output
        // ============================================================================

        bool FFmpegDrmVideoOutput::initDrmDisplay()
        {
          OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Initializing DRM display";

          // Strategy: Find Qt EGLFS's DRM fd in /proc/self/fd and dup() it
          // This shares DRM master context so we can use planes
          bool foundQtFd = false;

          // Scan /proc/self/fd for existing DRM fds opened by Qt EGLFS
          DIR *dir = opendir("/proc/self/fd");
          if (dir)
          {
            struct dirent *entry;
            while ((entry = readdir(dir)) != nullptr)
            {
              if (entry->d_type != DT_LNK)
                continue;

              char linkPath[280];
              char targetPath[280];
              snprintf(linkPath, sizeof(linkPath), "/proc/self/fd/%s", entry->d_name);

              ssize_t len = readlink(linkPath, targetPath, sizeof(targetPath) - 1);
              if (len > 0)
              {
                targetPath[len] = '\0';
                // Qt EGLFS may hold card0 or card1 depending on probe order, so
                // match any card node. Duplicating the fd shares Qt's DRM
                // master, which is what lets us drive a plane without taking
                // the display over from EGLFS.
                if (strstr(targetPath, "/dev/dri/card") != nullptr)
                {
                  int existingFd = atoi(entry->d_name);
                  // Dup the fd to share the DRM master context
                  drmFd_ = dup(existingFd);
                  if (drmFd_ >= 0)
                  {
                    foundQtFd = true;
                    ownsDrmFd_ = true; // We own the dup'd fd and must close it
                    OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Found Qt's DRM fd "
                                       << existingFd << " (" << targetPath
                                       << "), dup'd to " << drmFd_;
                    break;
                  }
                }
              }
            }
            closedir(dir);
          }

          // Fallback: open our own DRM device
          if (!foundQtFd)
          {
            drmFd_ = ::open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
            if (drmFd_ < 0)
            {
              OPENAUTO_LOG(error)
                  << "[FFmpegDrmVideoOutput] Failed to open /dev/dri/card0: "
                  << strerror(errno);
              return false;
            }
            ownsDrmFd_ = true;
            OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Opened own DRM fd: " << drmFd_;

            // Try to become DRM master (will likely fail if Qt has it)
            if (drmSetMaster(drmFd_) == 0)
            {
              drmMaster_ = true;
              OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Acquired DRM master";
            }
            else
            {
              OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] Could not acquire DRM master - Qt EGLFS holds it";
            }
          }

          // Enable universal planes (required to access overlay planes)
          if (drmSetClientCap(drmFd_, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) < 0)
          {
            OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] Could not enable universal planes";
          }

          // Enable client capability for atomic modesetting
          if (drmSetClientCap(drmFd_, DRM_CLIENT_CAP_ATOMIC, 1) < 0)
          {
            OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] Atomic modesetting not "
                                     "available, using legacy";
          }

          // Get DRM resources
          drmModeRes *resources = drmModeGetResources(drmFd_);
          if (!resources)
          {
            OPENAUTO_LOG(error) << "[FFmpegDrmVideoOutput] Failed to get DRM resources";
            return false;
          }

          // Find a connected connector (prefer HDMI)
          drmModeConnector *connector = nullptr;
          for (int i = 0; i < resources->count_connectors; i++)
          {
            drmModeConnector *conn =
                drmModeGetConnector(drmFd_, resources->connectors[i]);
            if (conn)
            {
              if (conn->connection == DRM_MODE_CONNECTED)
              {
                connector = conn;
                connectorId_ = conn->connector_id;
                OPENAUTO_LOG(info)
                    << "[FFmpegDrmVideoOutput] Found connected display: connector "
                    << connectorId_;
                break;
              }
              drmModeFreeConnector(conn);
            }
          }

          if (!connector)
          {
            OPENAUTO_LOG(error) << "[FFmpegDrmVideoOutput] No connected display found";
            drmModeFreeResources(resources);
            return false;
          }

          // Get the current mode or find a suitable one
          if (connector->count_modes > 0)
          {
            // Prefer current mode, otherwise use first available
            mode_ = connector->modes[0];
            for (int i = 0; i < connector->count_modes; i++)
            {
              // Look for preferred mode
              if (connector->modes[i].type & DRM_MODE_TYPE_PREFERRED)
              {
                mode_ = connector->modes[i];
                break;
              }
            }
            OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Display mode: "
                               << mode_.hdisplay << "x" << mode_.vdisplay << "@"
                               << mode_.vrefresh << "Hz";
          }
          else
          {
            OPENAUTO_LOG(error) << "[FFmpegDrmVideoOutput] No display modes available";
            drmModeFreeConnector(connector);
            drmModeFreeResources(resources);
            return false;
          }

          // Find CRTC for this connector
          if (connector->encoder_id)
          {
            drmModeEncoder *encoder = drmModeGetEncoder(drmFd_, connector->encoder_id);
            if (encoder)
            {
              crtcId_ = encoder->crtc_id;
              drmModeFreeEncoder(encoder);
            }
          }

          if (crtcId_ == 0 && resources->count_crtcs > 0)
          {
            crtcId_ = resources->crtcs[0];
          }

          if (crtcId_ == 0)
          {
            OPENAUTO_LOG(error) << "[FFmpegDrmVideoOutput] No CRTC available";
            drmModeFreeConnector(connector);
            drmModeFreeResources(resources);
            return false;
          }

          // Translate the CRTC id into an index: drmModePlane::possible_crtcs is
          // a bitmask of CRTC *indices*, not ids. Hardcoding bit 0 picks planes
          // that cannot drive this CRTC on multi-CRTC hardware.
          uint32_t crtcIndex = 0;
          for (int i = 0; i < resources->count_crtcs; i++)
          {
            if (resources->crtcs[i] == crtcId_)
            {
              crtcIndex = static_cast<uint32_t>(i);
              break;
            }
          }

          OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Using CRTC: " << crtcId_
                             << " (index " << crtcIndex << ")";

          drmModeFreeConnector(connector);
          drmModeFreeResources(resources);

          // ================================================================
          // Dynamic Plane Enumeration
          // ================================================================
          // Enumerate available DRM planes and find:
          // - Overlay plane for video (preferred) or Primary as fallback
          // - Cursor plane for hardware cursor
          // This replaces hardcoded plane IDs for portability across devices

          uint32_t foundOverlayPlane = 0;
          uint32_t foundPrimaryPlane = 0;
          uint32_t foundCursorPlane = 0;

          drmModePlaneResPtr planeRes = drmModeGetPlaneResources(drmFd_);
          if (planeRes)
          {
            OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Enumerating " << planeRes->count_planes << " DRM planes";

            for (uint32_t i = 0; i < planeRes->count_planes; i++)
            {
              drmModePlanePtr plane = drmModeGetPlane(drmFd_, planeRes->planes[i]);
              if (!plane)
                continue;

              // Check if this plane can be used with our CRTC
              if (!(plane->possible_crtcs & (1u << crtcIndex)))
              {
                drmModeFreePlane(plane);
                continue;
              }

              // Get the plane type property
              drmModeObjectPropertiesPtr props =
                  drmModeObjectGetProperties(drmFd_, plane->plane_id, DRM_MODE_OBJECT_PLANE);
              if (props)
              {
                for (uint32_t j = 0; j < props->count_props; j++)
                {
                  drmModePropertyPtr prop = drmModeGetProperty(drmFd_, props->props[j]);
                  if (prop && strcmp(prop->name, "type") == 0)
                  {
                    uint64_t planeType = props->prop_values[j];
                    // DRM_PLANE_TYPE_OVERLAY = 0
                    // DRM_PLANE_TYPE_PRIMARY = 1
                    // DRM_PLANE_TYPE_CURSOR = 2
                    const char *typeName = "Unknown";
                    if (planeType == 0)
                    {
                      typeName = "Overlay";
                      if (foundOverlayPlane == 0)
                        foundOverlayPlane = plane->plane_id;
                    }
                    else if (planeType == 1)
                    {
                      typeName = "Primary";
                      if (foundPrimaryPlane == 0)
                        foundPrimaryPlane = plane->plane_id;
                    }
                    else if (planeType == 2)
                    {
                      typeName = "Cursor";
                      if (foundCursorPlane == 0)
                        foundCursorPlane = plane->plane_id;
                    }

                    OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Plane " << plane->plane_id
                                       << " type: " << typeName << " (" << planeType << ")";
                    drmModeFreeProperty(prop);
                    break;
                  }
                  if (prop)
                    drmModeFreeProperty(prop);
                }
                drmModeFreeObjectProperties(props);
              }

              drmModeFreePlane(plane);
            }

            drmModeFreePlaneResources(planeRes);
          }
          else
          {
            OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] Could not enumerate planes";
          }

          // Select video plane: prefer overlay, fallback to primary
          if (foundOverlayPlane != 0)
          {
            planeId_ = foundOverlayPlane;
            OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Using Overlay plane " << planeId_ << " for video";
          }
          else if (foundPrimaryPlane != 0)
          {
            planeId_ = foundPrimaryPlane;
            OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Using Primary plane " << planeId_ << " for video (no overlay available)";
          }
          else
          {
            OPENAUTO_LOG(error) << "[FFmpegDrmVideoOutput] No suitable plane found for video";
            return false;
          }

          // Set cursor plane (static member for cursor API)
          if (foundCursorPlane != 0)
          {
            cursorPlaneId_ = foundCursorPlane;
            OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Using Cursor plane " << cursorPlaneId_;
          }
          else
          {
            OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] No cursor plane found, hardware cursor disabled";
            cursorPlaneId_ = 0;
          }

          // Setup BT.709 color encoding on the plane to prevent purple/green tint
          setupColorEncoding();

          drmInitialized_ = true;
          OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] DRM initialized - connector: "
                             << connectorId_ << ", CRTC: " << crtcId_
                             << ", plane: " << planeId_;
          return true;
        }

        // ============================================================================
        // setupColorEncoding() - Configure BT.709 color encoding on DRM plane
        // ============================================================================
        // The RK3229 VOP supports COLOR_ENCODING property to specify the YCbCr
        // color encoding. Android Auto uses BT.709 (HDTV standard), so we must
        // set this property to avoid the purple/green tint that occurs when
        // the driver defaults to BT.601 (SDTV).
        // ============================================================================

        void FFmpegDrmVideoOutput::setupColorEncoding()
        {
          if (drmFd_ < 0 || planeId_ == 0)
          {
            OPENAUTO_LOG(warning)
                << "[FFmpegDrmVideoOutput] Cannot setup color encoding - DRM not ready";
            return;
          }

          // Get plane properties
          drmModeObjectPropertiesPtr props =
              drmModeObjectGetProperties(drmFd_, planeId_, DRM_MODE_OBJECT_PLANE);
          if (!props)
          {
            OPENAUTO_LOG(warning)
                << "[FFmpegDrmVideoOutput] Could not get plane properties";
            return;
          }

          // Search for COLOR_ENCODING property
          uint32_t colorEncodingPropId = 0;
          uint64_t bt709Value = 0;
          bool foundBt709 = false;

          for (uint32_t i = 0; i < props->count_props; i++)
          {
            drmModePropertyPtr prop = drmModeGetProperty(drmFd_, props->props[i]);
            if (!prop)
              continue;

            if (strcmp(prop->name, "COLOR_ENCODING") == 0)
            {
              colorEncodingPropId = prop->prop_id;

              // Find BT.709 enum value
              for (int j = 0; j < prop->count_enums; j++)
              {
                if (strstr(prop->enums[j].name, "709") != nullptr ||
                    strcmp(prop->enums[j].name, "ITU-R BT.709 YCbCr") == 0)
                {
                  bt709Value = prop->enums[j].value;
                  foundBt709 = true;
                  OPENAUTO_LOG(info)
                      << "[FFmpegDrmVideoOutput] Found BT.709 color encoding: "
                      << prop->enums[j].name << " (value=" << bt709Value << ")";
                  break;
                }
              }
              drmModeFreeProperty(prop);
              break;
            }
            drmModeFreeProperty(prop);
          }

          drmModeFreeObjectProperties(props);

          // Set BT.709 if property was found
          if (colorEncodingPropId != 0 && foundBt709)
          {
            int ret = drmModeObjectSetProperty(drmFd_, planeId_, DRM_MODE_OBJECT_PLANE,
                                               colorEncodingPropId, bt709Value);
            if (ret == 0)
            {
              OPENAUTO_LOG(info)
                  << "[FFmpegDrmVideoOutput] Set COLOR_ENCODING to BT.709";
            }
            else
            {
              OPENAUTO_LOG(warning)
                  << "[FFmpegDrmVideoOutput] Failed to set COLOR_ENCODING: "
                  << strerror(-ret);
            }
          }
          else if (colorEncodingPropId == 0)
          {
            OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Plane does not support "
                                  "COLOR_ENCODING property";
          }
          else
          {
            OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] BT.709 value not found in "
                                     "COLOR_ENCODING enum";
          }

          // Note: We use legacy drmModeSetPlane API (not atomic) since we take DRM master
        }

        // ============================================================================
        // setupAtomicProperties() - Get plane property IDs for atomic API
        // ============================================================================
        // The atomic DRM API allows setting plane properties without being DRM master.
        // This is critical when Qt EGLFS holds DRM master for the primary plane.
        // ============================================================================

        void FFmpegDrmVideoOutput::setupAtomicProperties()
        {
          if (drmFd_ < 0 || planeId_ == 0)
          {
            OPENAUTO_LOG(warning)
                << "[FFmpegDrmVideoOutput] Cannot setup atomic - DRM not ready";
            return;
          }

          // Check if atomic is supported
          if (drmSetClientCap(drmFd_, DRM_CLIENT_CAP_ATOMIC, 1) != 0)
          {
            OPENAUTO_LOG(warning)
                << "[FFmpegDrmVideoOutput] Atomic modesetting not supported, using legacy API";
            atomicSupported_ = false;
            return;
          }

          // Get plane properties
          drmModeObjectPropertiesPtr props =
              drmModeObjectGetProperties(drmFd_, planeId_, DRM_MODE_OBJECT_PLANE);
          if (!props)
          {
            OPENAUTO_LOG(warning)
                << "[FFmpegDrmVideoOutput] Could not get plane properties for atomic";
            atomicSupported_ = false;
            return;
          }

          // Property name to member pointer mapping
          struct PropMapping
          {
            const char *name;
            uint32_t *dest;
          };
          PropMapping mappings[] = {
              {"FB_ID", &planePropFbId_},
              {"CRTC_ID", &planePropCrtcId_},
              {"CRTC_X", &planePropCrtcX_},
              {"CRTC_Y", &planePropCrtcY_},
              {"CRTC_W", &planePropCrtcW_},
              {"CRTC_H", &planePropCrtcH_},
              {"SRC_X", &planePropSrcX_},
              {"SRC_Y", &planePropSrcY_},
              {"SRC_W", &planePropSrcW_},
              {"SRC_H", &planePropSrcH_}};

          for (uint32_t i = 0; i < props->count_props; i++)
          {
            drmModePropertyPtr prop = drmModeGetProperty(drmFd_, props->props[i]);
            if (!prop)
              continue;

            for (auto &m : mappings)
            {
              if (strcmp(prop->name, m.name) == 0)
              {
                *m.dest = prop->prop_id;
                break;
              }
            }
            drmModeFreeProperty(prop);
          }

          drmModeFreeObjectProperties(props);

          // Verify all required properties were found
          if (planePropFbId_ && planePropCrtcId_ && planePropCrtcX_ &&
              planePropCrtcY_ && planePropCrtcW_ && planePropCrtcH_ &&
              planePropSrcX_ && planePropSrcY_ && planePropSrcW_ && planePropSrcH_)
          {
            atomicSupported_ = true;
            OPENAUTO_LOG(info)
                << "[FFmpegDrmVideoOutput] Atomic API enabled for overlay plane "
                << planeId_;
          }
          else
          {
            atomicSupported_ = false;
            OPENAUTO_LOG(warning)
                << "[FFmpegDrmVideoOutput] Missing atomic properties, using legacy API";
          }
        }

        // ============================================================================
        // init() - Start the pipeline
        // ============================================================================

        bool FFmpegDrmVideoOutput::init()
        {
          std::lock_guard<decltype(mutex_)> lock(mutex_);

          OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] init() - Starting pipeline";

          if (!codecCtx_ || !drmInitialized_)
          {
            OPENAUTO_LOG(error)
                << "[FFmpegDrmVideoOutput] Cannot init - not properly opened";
            return false;
          }

          if (isActive_.load())
          {
            OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] Already active";
            return true;
          }

          isActive_.store(true);
          frameCount_ = 0;

          // Initialize cursor based on configuration
          // cursorEnabled_ controls whether DRM hardware cursor is active
          cursorEnabled_ = configuration_->showCursor();
          if (cursorEnabled_)
          {
            OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Cursor enabled in "
                                  "configuration, initializing DRM cursor";
            initCursor();
          }
          else
          {
            OPENAUTO_LOG(info)
                << "[FFmpegDrmVideoOutput] Cursor disabled in configuration";
          }

          OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Pipeline started successfully";
          return true;
        }

        // ============================================================================
        // write() - Decode and display H.264 frame
        // ============================================================================

        void FFmpegDrmVideoOutput::write(uint64_t timestamp,
                                         const aasdk::common::DataConstBuffer &buffer)
        {
          std::lock_guard<decltype(mutex_)> lock(mutex_);

          if (!isActive_.load() || !codecCtx_)
          {
            return;
          }

          if (buffer.size == 0 || buffer.cdata == nullptr)
          {
            OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] Received empty buffer";
            return;
          }

          // Debug logging for first frames
          if (frameCount_ < 5)
          {
            OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Frame " << frameCount_
                               << " - size: " << buffer.size << " bytes";
          }

          // Parse and decode the H.264 data
          const uint8_t *data = buffer.cdata;
          int dataSize = static_cast<int>(buffer.size);

          // Pull every frame the decoder has ready and hand it to the display.
          auto drainFrames = [this]() -> int
          {
            int produced = 0;

            while (true)
            {
              int ret = avcodec_receive_frame(codecCtx_, frame_);

              // EAGAIN/EOF: nothing more buffered. ENOBUFS: the RK3229 VPU
              // driver is still negotiating, which is expected during startup.
              if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF ||
                  ret == AVERROR(ENOBUFS))
              {
                break;
              }

              if (ret < 0)
              {
                char errBuf[256];
                av_strerror(ret, errBuf, sizeof(errBuf));
                OPENAUTO_LOG(warning)
                    << "[FFmpegDrmVideoOutput] Receive frame error: " << errBuf;
                break;
              }

              // Validate frame dimensions before attempting to display, so a
              // half-negotiated format cannot crash the KMS path.
              if (frame_->width <= 0 || frame_->height <= 0)
              {
                if (frameCount_ < 5)
                {
                  OPENAUTO_LOG(warning)
                      << "[FFmpegDrmVideoOutput] Invalid frame dimensions: "
                      << frame_->width << "x" << frame_->height;
                }
                av_frame_unref(frame_);
                break;
              }

              if (!displayFrame(frame_) && frameCount_ < 5)
              {
                OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] Failed to display "
                                         "frame " << frameCount_;
              }

              ++produced;
              av_frame_unref(frame_);
            }

            return produced;
          };

          while (dataSize > 0)
          {
            // Parse NAL units
            int parsedLen =
                av_parser_parse2(parser_, codecCtx_, &packet_->data, &packet_->size,
                                 data, dataSize, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
            if (parsedLen < 0)
            {
              OPENAUTO_LOG(error) << "[FFmpegDrmVideoOutput] Parser error";
              break;
            }

            // A parser that consumed nothing cannot advance this loop; it needs
            // more input. Process any packet it emitted, then stop - otherwise
            // the loop spins forever while holding mutex_ and blocking the ASIO
            // strand.
            const bool madeProgress = (parsedLen > 0);

            data += parsedLen;
            dataSize -= parsedLen;

            if (packet_->size > 0)
            {
              int ret = avcodec_send_packet(codecCtx_, packet_);

              // EAGAIN means the packet was NOT consumed: the decoder already
              // holds a full frame. Drain it and retry rather than dropping the
              // packet, which desynchronises the stream.
              if (ret == AVERROR(EAGAIN))
              {
                drainFrames();
                ret = avcodec_send_packet(codecCtx_, packet_);
              }

              if (ret == AVERROR(EAGAIN))
              {
                // Still full even after draining - drop deliberately and count it.
                ++droppedFrames_;
                if (droppedFrames_ == 1 || droppedFrames_ % 100 == 0)
                {
                  OPENAUTO_LOG(warning)
                      << "[FFmpegDrmVideoOutput] Decoder backpressure, dropped "
                      << droppedFrames_ << " packet(s)";
                }
              }
              else if (ret < 0 && ret != AVERROR_EOF)
              {
                char errBuf[256];
                av_strerror(ret, errBuf, sizeof(errBuf));
                OPENAUTO_LOG(warning)
                    << "[FFmpegDrmVideoOutput] Send packet error: " << errBuf;
              }
              else
              {
                drainFrames();
              }
            }

            if (!madeProgress)
            {
              break;
            }
          }

          frameCount_++;
          if (frameCount_ % 300 == 0)
          {
            OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Processed " << frameCount_
                               << " frames";
          }
        }

        // ============================================================================
        // displayFrame() - Display decoded frame via DRM
        // ============================================================================

        bool FFmpegDrmVideoOutput::displayFrame(AVFrame *frame)
        {
          if (!frame || !drmInitialized_)
          {
            return false;
          }

          // get_format_callback() decided the real outcome; if it never saw
          // DRM_PRIME the decode is running on the CPU even though the
          // v4l2-request decoder was selected. Surface that once instead of
          // silently rendering at software speed.
          static bool warnedNoDrmPrime = false;
          if (!warnedNoDrmPrime && usingHwAccel_ && !g_drmPrimeSelected.load())
          {
            warnedNoDrmPrime = true;
            OPENAUTO_LOG(warning)
                << "[FFmpegDrmVideoOutput] Decoder negotiated a software pixel "
                   "format despite DRM PRIME being available - verify that "
                   "h264_v4l2request could open the rkvdec device";
          }

          // Check if we have DRM Prime data (zero-copy from hardware decoder)
          if (frame->format == AV_PIX_FMT_DRM_PRIME)
          {
            // ================================================================
            // HARDWARE ACCELERATED PATH (DRM Prime / Zero-Copy)
            // ================================================================

            // CRITICAL: Check frame->data[0] is not null before casting
            // During VPU driver negotiation, this can be null and cause segfault
            if (frame->data[0] == nullptr)
            {
              OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] DRM Prime frame data is "
                                       "null (driver negotiation in progress)";
              return false;
            }

            // Get DRM frame descriptor
            AVDRMFrameDescriptor *desc = (AVDRMFrameDescriptor *)frame->data[0];
            if (!desc)
            {
              OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] No DRM frame descriptor";
              return false;
            }

            // Validate descriptor
            if (desc->nb_layers < 1 || desc->nb_objects < 1)
            {
              OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] Invalid DRM descriptor";
              return false;
            }

            // Import the DMA-BUFs into GEM handles. One AVDRMFrameDescriptor can
            // carry several objects and each needs its own handle closed, so all
            // of them are tracked per frame instead of keeping only the first.
            int nbObjects = std::min(desc->nb_objects, 4);

            uint32_t objectHandles[4] = {0};
            for (int i = 0; i < nbObjects; i++)
            {
              int ret = drmPrimeFDToHandle(drmFd_, desc->objects[i].fd,
                                           &objectHandles[i]);
              if (ret < 0)
              {
                OPENAUTO_LOG(warning)
                    << "[FFmpegDrmVideoOutput] Failed to get handle from FD: "
                    << strerror(errno);
                int imported = i; // close everything imported so far
                closeGemHandles(drmFd_, objectHandles, imported);
                return false;
              }
            }

            // Set up plane parameters from layer info
            const AVDRMLayerDescriptor *layer = &desc->layers[0];
            const uint32_t drmFormat = layer->format;

            uint32_t planeHandles[4] = {0};
            uint32_t pitches[4] = {0};
            uint32_t offsets[4] = {0};
            uint64_t modifiers[4] = {0};

            int nbPlanes = std::min(layer->nb_planes, 4);
            for (int i = 0; i < nbPlanes; i++)
            {
              const int objIdx = layer->planes[i].object_index;
              if (objIdx < 0 || objIdx >= nbObjects)
              {
                OPENAUTO_LOG(warning)
                    << "[FFmpegDrmVideoOutput] Invalid DRM plane object index";
                closeGemHandles(drmFd_, objectHandles, nbObjects);
                return false;
              }

              planeHandles[i] = objectHandles[objIdx];
              pitches[i] = layer->planes[i].pitch;
              offsets[i] = layer->planes[i].offset;
              modifiers[i] = desc->objects[objIdx].format_modifier;
            }

            // Create framebuffer
            uint32_t fbId = 0;
            int ret = drmModeAddFB2WithModifiers(
                drmFd_, frame->width, frame->height, drmFormat, planeHandles, pitches,
                offsets, modifiers, &fbId, DRM_MODE_FB_MODIFIERS);
            if (ret < 0)
            {
              // Try without modifiers
              ret = drmModeAddFB2(drmFd_, frame->width, frame->height, drmFormat,
                                  planeHandles, pitches, offsets, &fbId, 0);
            }

            if (ret < 0)
            {
              if (frameCount_ < 5 || frameCount_ % 300 == 0)
              {
                OPENAUTO_LOG(warning)
                    << "[FFmpegDrmVideoOutput] Failed to create framebuffer: "
                    << strerror(-ret);
              }
              // The framebuffer never took ownership of the handles.
              closeGemHandles(drmFd_, objectHandles, nbObjects);
              return false;
            }

            // Set the plane to display the framebuffer (scaled to display)
            // Use legacy API - we have DRM master after stealing from Qt
            ret = drmModeSetPlane(
                drmFd_, planeId_, crtcId_, fbId, 0, 0, 0, mode_.hdisplay,
                mode_.vdisplay, // Display area (full screen)
                0, 0, frame->width << 16,
                frame->height << 16); // Source area (16.16 fixed point)

            if (ret < 0)
            {
              if (frameCount_ < 5 || frameCount_ % 300 == 0)
              {
                OPENAUTO_LOG(warning)
                    << "[FFmpegDrmVideoOutput] Failed to set plane: " << strerror(-ret);
              }
              drmModeRmFB(drmFd_, fbId);
              closeGemHandles(drmFd_, objectHandles, nbObjects);
              return false;
            }

            // The plane now scans out this frame: one presented AA frame.
            common::FrameCounter::instance().addVideoFrame();

            // ================================================================
            // BUFFER LIFECYCLE MANAGEMENT
            // ================================================================
            // The DRM Prime buffer is owned by FFmpeg's buffer pool.
            // We must keep a reference to the AVFrame until the DRM plane
            // is no longer using it (i.e., after the NEXT frame is displayed).
            // This prevents tearing and memory corruption.

            // Release the frame from 2 frames ago (safe to free now)
            if (previousDisplayedFrame_ != nullptr)
            {
              av_frame_free(&previousDisplayedFrame_);
            }

            // Rotate frame references
            previousDisplayedFrame_ = displayedFrame_;

            // Clone current frame to keep its buffer alive
            displayedFrame_ = av_frame_clone(frame);
            if (!displayedFrame_)
            {
              OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] Failed to clone frame "
                                       "for buffer retention";
              // Continue anyway - may cause minor artifacts
            }

            // The framebuffer that was on screen until this SetPlane is now
            // replaced: remove it and release every GEM handle it used.
            if (previousFbId_ != 0)
            {
              drmModeRmFB(drmFd_, previousFbId_);
            }
            closeGemHandles(drmFd_, previousHandles_, previousHandleCount_);

            previousFbId_ = currentFbId_;
            for (int i = 0; i < 4; ++i)
            {
              previousHandles_[i] = currentHandles_[i];
            }
            previousHandleCount_ = currentHandleCount_;

            currentFbId_ = fbId;
            for (int i = 0; i < 4; ++i)
            {
              currentHandles_[i] = objectHandles[i];
            }
            currentHandleCount_ = nbObjects;

            if (frameCount_ < 5)
            {
              OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Displayed DRM Prime frame "
                                 << frameCount_ << " (" << frame->width << "x"
                                 << frame->height << ")";
            }

            return true;
          }
          else
          {
            // ================================================================
            // SOFTWARE FALLBACK PATH (YUV -> RGB conversion)
            // ================================================================
            return displaySoftwareFrame(frame);
          }
        }

        // ============================================================================
        // displaySoftwareFrame() - Display software-decoded frame via DRM
        // ============================================================================

        bool FFmpegDrmVideoOutput::displaySoftwareFrame(AVFrame *frame)
        {
          if (frameCount_ < 5)
          {
            const char *swPixFmt = av_get_pix_fmt_name((AVPixelFormat)frame->format);
            if (!swPixFmt)
              swPixFmt = "unknown";
            OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Software decode path: "
                               << swPixFmt << " " << frame->width << "x"
                               << frame->height;
          }

          // The phone can renegotiate resolution (720p -> 1080p) on the same
          // stream. The dumb buffer and swscale context are sized for the first
          // frame, so they must be rebuilt when the geometry changes or
          // sws_scale() writes past the end of the mapping.
          if (swDumbHandle_ != 0 &&
              (swFrameWidth_ != frame->width || swFrameHeight_ != frame->height))
          {
            OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Video geometry changed ("
                               << swFrameWidth_ << "x" << swFrameHeight_ << " -> "
                               << frame->width << "x" << frame->height
                               << "), rebuilding software buffer";
            releaseSoftwareBuffer();
          }

          // Create persistent dumb buffer if not already created
          if (swDumbHandle_ == 0)
          {
            // Round the width up so the pitch satisfies the VOP's 64-byte stride
            // requirement (64 / 4 bytes-per-pixel = 16 pixels).
            uint32_t alignedWidth = alignStride(frame->width, 4) / 4;

            struct drm_mode_create_dumb createReq = {};
            createReq.width = alignedWidth; // Use aligned width for proper stride
            createReq.height = frame->height;
            createReq.bpp = 32; // ARGB8888

            if (ioctl(drmFd_, DRM_IOCTL_MODE_CREATE_DUMB, &createReq) < 0)
            {
              OPENAUTO_LOG(error)
                  << "[FFmpegDrmVideoOutput] Failed to create dumb buffer: "
                  << strerror(errno);
              return false;
            }

            // Verify stride alignment
            if (createReq.pitch % RK_VOP_STRIDE_ALIGNMENT != 0)
            {
              OPENAUTO_LOG(warning)
                  << "[FFmpegDrmVideoOutput] Dumb buffer pitch " << createReq.pitch
                  << " not " << RK_VOP_STRIDE_ALIGNMENT << "-byte aligned";
            }

            swDumbHandle_ = createReq.handle;
            swDumbSize_ = createReq.size;
            swDumbPitch_ = createReq.pitch; // Store pitch for swscale

            // Map the buffer
            struct drm_mode_map_dumb mapReq = {};
            mapReq.handle = swDumbHandle_;

            if (ioctl(drmFd_, DRM_IOCTL_MODE_MAP_DUMB, &mapReq) < 0)
            {
              OPENAUTO_LOG(error) << "[FFmpegDrmVideoOutput] Failed to map dumb buffer";
              struct drm_mode_destroy_dumb destroyReq = {swDumbHandle_};
              ioctl(drmFd_, DRM_IOCTL_MODE_DESTROY_DUMB, &destroyReq);
              swDumbHandle_ = 0;
              return false;
            }

            swDumbMap_ = mmap(0, createReq.size, PROT_READ | PROT_WRITE, MAP_SHARED,
                              drmFd_, mapReq.offset);
            if (swDumbMap_ == MAP_FAILED)
            {
              OPENAUTO_LOG(error)
                  << "[FFmpegDrmVideoOutput] Failed to mmap dumb buffer";
              struct drm_mode_destroy_dumb destroyReq = {swDumbHandle_};
              ioctl(drmFd_, DRM_IOCTL_MODE_DESTROY_DUMB, &destroyReq);
              swDumbHandle_ = 0;
              swDumbMap_ = nullptr;
              return false;
            }

            // Create framebuffer for the dumb buffer
            // Use actual video width (not aligned width) for display
            if (drmModeAddFB(drmFd_, frame->width, frame->height, 24, 32,
                             createReq.pitch, swDumbHandle_, &swDumbFbId_) < 0)
            {
              OPENAUTO_LOG(error) << "[FFmpegDrmVideoOutput] Failed to create "
                                     "framebuffer for dumb buffer";
              munmap(swDumbMap_, swDumbSize_);
              struct drm_mode_destroy_dumb destroyReq = {swDumbHandle_};
              ioctl(drmFd_, DRM_IOCTL_MODE_DESTROY_DUMB, &destroyReq);
              swDumbHandle_ = 0;
              swDumbMap_ = nullptr;
              return false;
            }

            OPENAUTO_LOG(info)
                << "[FFmpegDrmVideoOutput] Created software fallback buffer: "
                << frame->width << "x" << frame->height << " (pitch=" << createReq.pitch
                << ", aligned to " << RK_VOP_STRIDE_ALIGNMENT << " bytes)";

            swFrameWidth_ = frame->width;
            swFrameHeight_ = frame->height;
          }

          // (Re)build the swscale context whenever the source format changes.
          if (swsCtx_ == nullptr || swFrameFormat_ != frame->format)
          {
            if (swsCtx_ != nullptr)
            {
              sws_freeContext(swsCtx_);
              swsCtx_ = nullptr;
            }

            swsCtx_ = sws_getContext(
                frame->width, frame->height, (AVPixelFormat)frame->format, // Source
                frame->width, frame->height, AV_PIX_FMT_BGRA,              // Dest (ARGB for DRM)
                SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (!swsCtx_)
            {
              OPENAUTO_LOG(error)
                  << "[FFmpegDrmVideoOutput] Failed to create swscale context";
              return false;
            }
            swFrameFormat_ = frame->format;
            OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Created swscale context for "
                                  "format conversion";
          }

          // Convert YUV to BGRA directly into the dumb buffer
          // Use actual buffer pitch (swDumbPitch_) for proper stride alignment
          uint8_t *dstData[4] = {(uint8_t *)swDumbMap_, nullptr, nullptr, nullptr};
          int dstLinesize[4] = {(int)swDumbPitch_, 0, 0,
                                0}; // Use stored pitch, not width*4

          int ret = sws_scale(swsCtx_, frame->data, frame->linesize, 0, frame->height,
                              dstData, dstLinesize);
          if (ret < 0)
          {
            OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] swscale failed";
            return false;
          }

          // Display the framebuffer using legacy API (we have DRM master)
          ret = drmModeSetPlane(drmFd_, planeId_, crtcId_, swDumbFbId_, 0, 0, 0,
                                mode_.hdisplay, mode_.vdisplay, 0, 0,
                                frame->width << 16, frame->height << 16);

          if (ret < 0)
          {
            if (frameCount_ < 5 || frameCount_ % 300 == 0)
            {
              OPENAUTO_LOG(warning)
                  << "[FFmpegDrmVideoOutput] Failed to set plane (SW): "
                  << strerror(-ret);
            }
            return false;
          }

          // Software fallback presented a frame too.
          common::FrameCounter::instance().addVideoFrame();

          return true;
        }

        // ============================================================================
        // stop() - Stop pipeline and release resources
        // ============================================================================

        void FFmpegDrmVideoOutput::stop()
        {
          OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] stop() called";

          std::lock_guard<decltype(mutex_)> lock(mutex_);

          if (!isActive_.load() && !codecCtx_)
          {
            OPENAUTO_LOG(debug) << "[FFmpegDrmVideoOutput] Already stopped";
            return;
          }

          isActive_.store(false);

          // Flush decoder
          if (codecCtx_ && frame_)
          {
            avcodec_send_packet(codecCtx_, nullptr);
            while (avcodec_receive_frame(codecCtx_, frame_) >= 0)
            {
              av_frame_unref(frame_);
            }
          }

          cleanupDecoder();
          // The cursor plane must be released while drmFd_ is still valid -
          // cleanupDrm() sets it to -1 and leaves the cursor FB/handle behind.
          cleanupCursor();
          cleanupDrm();

          OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Stopped. Total frames: "
                             << frameCount_;
        }

        // ============================================================================
        // cleanupDecoder() - Release FFmpeg resources
        // ============================================================================

        void FFmpegDrmVideoOutput::cleanupDecoder()
        {
          // Release displayed frame references (buffer pooling cleanup)
          if (displayedFrame_)
          {
            av_frame_free(&displayedFrame_);
            displayedFrame_ = nullptr;
          }

          if (previousDisplayedFrame_)
          {
            av_frame_free(&previousDisplayedFrame_);
            previousDisplayedFrame_ = nullptr;
          }

          // Release swscale context
          if (swsCtx_)
          {
            sws_freeContext(swsCtx_);
            swsCtx_ = nullptr;
          }

          if (frame_)
          {
            av_frame_free(&frame_);
            frame_ = nullptr;
          }

          if (packet_)
          {
            av_packet_free(&packet_);
            packet_ = nullptr;
          }

          if (parser_)
          {
            av_parser_close(parser_);
            parser_ = nullptr;
          }

          if (codecCtx_)
          {
            avcodec_free_context(&codecCtx_);
            codecCtx_ = nullptr;
          }

          if (hwDeviceCtx_)
          {
            av_buffer_unref(&hwDeviceCtx_);
            hwDeviceCtx_ = nullptr;
          }

          codec_ = nullptr;
          usingHwAccel_ = false;
          OPENAUTO_LOG(debug) << "[FFmpegDrmVideoOutput] Decoder cleaned up";
        }

        // ============================================================================
        // releaseSoftwareBuffer() - Tear down the dumb buffer + swscale context
        // ============================================================================

        void FFmpegDrmVideoOutput::releaseSoftwareBuffer()
        {
          if (swDumbFbId_ != 0 && drmFd_ >= 0)
          {
            drmModeRmFB(drmFd_, swDumbFbId_);
          }
          swDumbFbId_ = 0;

          if (swDumbMap_ != nullptr && swDumbSize_ > 0)
          {
            munmap(swDumbMap_, swDumbSize_);
          }
          swDumbMap_ = nullptr;
          swDumbSize_ = 0;

          if (swDumbHandle_ != 0 && drmFd_ >= 0)
          {
            struct drm_mode_destroy_dumb destroyReq = {};
            destroyReq.handle = swDumbHandle_;
            ioctl(drmFd_, DRM_IOCTL_MODE_DESTROY_DUMB, &destroyReq);
          }
          swDumbHandle_ = 0;
          swDumbPitch_ = 0;

          if (swsCtx_ != nullptr)
          {
            sws_freeContext(swsCtx_);
            swsCtx_ = nullptr;
          }

          swFrameWidth_ = 0;
          swFrameHeight_ = 0;
          swFrameFormat_ = -1;
        }

        // ============================================================================
        // cleanupDrm() - Release DRM resources
        // ============================================================================

        void FFmpegDrmVideoOutput::cleanupDrm()
        {
          // First, disable the overlay plane to avoid atomic errors when Qt resumes
          if (drmFd_ >= 0 && planeId_ != 0 && crtcId_ != 0)
          {
            // Disable the plane by setting FB_ID to 0
            int ret = drmModeSetPlane(drmFd_, planeId_, 0, 0, 0,
                                      0, 0, 0, 0, 0, 0, 0, 0);
            if (ret == 0)
            {
              OPENAUTO_LOG(debug) << "[FFmpegDrmVideoOutput] Disabled overlay plane " << planeId_;
            }
            else
            {
              OPENAUTO_LOG(warning) << "[FFmpegDrmVideoOutput] Failed to disable plane: " << strerror(-ret);
            }
          }

          // Clean up software fallback dumb buffer
          releaseSoftwareBuffer();

          // Clean up GEM handles (all objects of each frame, not just the first)
          closeGemHandles(drmFd_, currentHandles_, currentHandleCount_);
          closeGemHandles(drmFd_, previousHandles_, previousHandleCount_);

          if (currentFbId_ != 0)
          {
            drmModeRmFB(drmFd_, currentFbId_);
            currentFbId_ = 0;
          }

          if (previousFbId_ != 0)
          {
            drmModeRmFB(drmFd_, previousFbId_);
            previousFbId_ = 0;
          }

          if (drmFd_ >= 0)
          {
            // Only drop master if we were the ones who acquired it. When the fd
            // was dup'd from Qt EGLFS it shares Qt's file description, and
            // dropping master here would break EGLFS rendering.
            if (drmMaster_)
            {
              drmDropMaster(drmFd_);
              drmMaster_ = false;
            }

            if (ownsDrmFd_)
            {
              close(drmFd_);
              OPENAUTO_LOG(debug) << "[FFmpegDrmVideoOutput] Closed DRM fd";
            }
            else
            {
              OPENAUTO_LOG(debug) << "[FFmpegDrmVideoOutput] Keeping Qt's DRM fd open";
            }
            drmFd_ = -1;
          }

          drmInitialized_ = false;
          ownsDrmFd_ = false;
          OPENAUTO_LOG(debug) << "[FFmpegDrmVideoOutput] DRM cleaned up";
        }

        // ============================================================================
        // Helper methods
        // ============================================================================

        int FFmpegDrmVideoOutput::getVideoWidth() const
        {
          auto resolution = configuration_->getVideoResolution();

          switch (resolution)
          {
          case aap_protobuf::service::media::sink::message::VideoCodecResolutionType::
              VIDEO_800x480:
            return 800;
          case aap_protobuf::service::media::sink::message::VideoCodecResolutionType::
              VIDEO_1280x720:
            return 1280;
          case aap_protobuf::service::media::sink::message::VideoCodecResolutionType::
              VIDEO_1920x1080:
            return 1920;
          default:
            return 800;
          }
        }

        int FFmpegDrmVideoOutput::getVideoHeight() const
        {
          auto resolution = configuration_->getVideoResolution();

          switch (resolution)
          {
          case aap_protobuf::service::media::sink::message::VideoCodecResolutionType::
              VIDEO_800x480:
            return 480;
          case aap_protobuf::service::media::sink::message::VideoCodecResolutionType::
              VIDEO_1280x720:
            return 720;
          case aap_protobuf::service::media::sink::message::VideoCodecResolutionType::
              VIDEO_1920x1080:
            return 1080;
          default:
            return 480;
          }
        }

        // ============================================================================
        // Cursor methods - DRM hardware cursor implementation
        // ============================================================================

        bool FFmpegDrmVideoOutput::initCursor()
        {
          std::lock_guard<std::mutex> lock(cursorMutex_);

          if (cursorInitialized_)
          {
            return true;
          }

          // Use the main DRM fd instead of opening a new one
          if (drmFd_ < 0)
          {
            OPENAUTO_LOG(warning)
                << "[FFmpegDrmVideoOutput] Cannot init cursor - DRM not initialized";
            return false;
          }

          // Without a cursor-type plane there is nothing to attach the sprite to;
          // plane id 0 would make every drmModeSetPlane() call fail.
          if (cursorPlaneId_ == 0)
          {
            OPENAUTO_LOG(warning)
                << "[FFmpegDrmVideoOutput] Cannot init cursor - no cursor plane";
            return false;
          }

          OPENAUTO_LOG(info)
              << "[FFmpegDrmVideoOutput] Initializing DRM plane-based cursor (plane "
              << cursorPlaneId_ << ")";

          // Store pointer to main DRM fd for static methods
          cursorDrmFdPtr_ = &drmFd_;
          cursorCrtcId_ = crtcId_;

          // Create cursor dumb buffer (64x64 ARGB8888)
          struct drm_mode_create_dumb createReq = {};
          createReq.width = cursorWidth_;
          createReq.height = cursorHeight_;
          createReq.bpp = 32;

          if (ioctl(drmFd_, DRM_IOCTL_MODE_CREATE_DUMB, &createReq) < 0)
          {
            OPENAUTO_LOG(warning)
                << "[FFmpegDrmVideoOutput] Failed to create cursor dumb buffer: "
                << strerror(errno);
            return false;
          }

          cursorBufferHandle_ = createReq.handle;

          // Create framebuffer for the cursor
          // Use DRM_FORMAT_ARGB8888 for transparency support
          uint32_t handles[4] = {cursorBufferHandle_, 0, 0, 0};
          uint32_t pitches[4] = {createReq.pitch, 0, 0, 0};
          uint32_t offsets[4] = {0, 0, 0, 0};

          if (drmModeAddFB2(drmFd_, cursorWidth_, cursorHeight_, DRM_FORMAT_ARGB8888,
                            handles, pitches, offsets, &cursorFbId_, 0) < 0)
          {
            OPENAUTO_LOG(warning)
                << "[FFmpegDrmVideoOutput] Failed to create cursor framebuffer: "
                << strerror(errno);
            // Cleanup dumb buffer
            struct drm_mode_destroy_dumb destroyReq = {};
            destroyReq.handle = cursorBufferHandle_;
            ioctl(drmFd_, DRM_IOCTL_MODE_DESTROY_DUMB, &destroyReq);
            cursorBufferHandle_ = 0;
            return false;
          }

          // Map and draw cursor image
          struct drm_mode_map_dumb mapReq = {};
          mapReq.handle = cursorBufferHandle_;

          if (ioctl(drmFd_, DRM_IOCTL_MODE_MAP_DUMB, &mapReq) < 0)
          {
            OPENAUTO_LOG(warning)
                << "[FFmpegDrmVideoOutput] Failed to map cursor buffer: "
                << strerror(errno);
            drmModeRmFB(drmFd_, cursorFbId_);
            cursorFbId_ = 0;
            struct drm_mode_destroy_dumb destroyReq = {};
            destroyReq.handle = cursorBufferHandle_;
            ioctl(drmFd_, DRM_IOCTL_MODE_DESTROY_DUMB, &destroyReq);
            cursorBufferHandle_ = 0;
            return false;
          }

          uint32_t *cursorData =
              (uint32_t *)mmap(0, createReq.size, PROT_READ | PROT_WRITE, MAP_SHARED,
                               drmFd_, mapReq.offset);
          if (cursorData == MAP_FAILED)
          {
            OPENAUTO_LOG(warning)
                << "[FFmpegDrmVideoOutput] Failed to mmap cursor buffer: "
                << strerror(errno);
            drmModeRmFB(drmFd_, cursorFbId_);
            cursorFbId_ = 0;
            struct drm_mode_destroy_dumb destroyReq = {};
            destroyReq.handle = cursorBufferHandle_;
            ioctl(drmFd_, DRM_IOCTL_MODE_DESTROY_DUMB, &destroyReq);
            cursorBufferHandle_ = 0;
            return false;
          }

          // Clear to transparent
          memset(cursorData, 0, createReq.size);

          // The dumb buffer pitch is decided by the driver, not by our width, so
          // index rows with the real stride instead of cursorWidth_.
          const int cursorStride = static_cast<int>(createReq.pitch / 4);

          // Draw a simple arrow cursor (white with black outline)
          const uint32_t white = 0xFFFFFFFF; // ARGB: opaque white
          const uint32_t black = 0xFF000000; // ARGB: opaque black

          // Draw arrow cursor shape (16x16 arrow)
          for (int y = 0; y < 16; y++)
          {
            for (int x = 0; x <= y && x < 12; x++)
            {
              if (x == 0 || x == y || y == 15)
              {
                // Outline
                cursorData[y * cursorStride + x] = black;
              }
              else
              {
                // Fill
                cursorData[y * cursorStride + x] = white;
              }
            }
          }
          // Arrow tail
          for (int y = 10; y < 16; y++)
          {
            for (int x = 4; x < 8; x++)
            {
              if (x == 4 || x == 7 || y == 15)
              {
                cursorData[y * cursorStride + x] = black;
              }
              else
              {
                cursorData[y * cursorStride + x] = white;
              }
            }
          }

          munmap(cursorData, createReq.size);

          cursorInitialized_ = true;
          cursorVisible_ = false;
          cursorX_ = 0;
          cursorY_ = 0;

          OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Cursor initialized on plane "
                             << cursorPlaneId_ << ", CRTC: " << cursorCrtcId_
                             << ", FB: " << cursorFbId_;
          return true;
        }

        void FFmpegDrmVideoOutput::cleanupCursor()
        {
          std::lock_guard<std::mutex> lock(cursorMutex_);

          if (!cursorInitialized_)
          {
            return;
          }

          // Disable cursor plane
          if (cursorDrmFdPtr_ && *cursorDrmFdPtr_ >= 0)
          {
            // Disable the cursor plane by setting FB to 0
            drmModeSetPlane(*cursorDrmFdPtr_, cursorPlaneId_, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                            0, 0);

            // Remove framebuffer
            if (cursorFbId_ != 0)
            {
              drmModeRmFB(*cursorDrmFdPtr_, cursorFbId_);
              cursorFbId_ = 0;
            }

            // Destroy dumb buffer
            if (cursorBufferHandle_ != 0)
            {
              struct drm_mode_destroy_dumb destroyReq = {};
              destroyReq.handle = cursorBufferHandle_;
              ioctl(*cursorDrmFdPtr_, DRM_IOCTL_MODE_DESTROY_DUMB, &destroyReq);
              cursorBufferHandle_ = 0;
            }
          }

          cursorDrmFdPtr_ = nullptr;
          cursorInitialized_ = false;
          cursorVisible_ = false;
          OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Cursor cleaned up";
        }

        void FFmpegDrmVideoOutput::updateCursorPosition(int x, int y)
        {
          std::lock_guard<std::mutex> lock(cursorMutex_);

          // Check if cursor is enabled in configuration
          if (!cursorEnabled_)
          {
            return;
          }

          if (!cursorInitialized_ || !cursorDrmFdPtr_ || *cursorDrmFdPtr_ < 0)
          {
            return;
          }

          // Store position
          cursorX_ = x;
          cursorY_ = y;

          // Set cursor plane position using drmModeSetPlane
          // This sets the cursor framebuffer at position (x, y) on the screen
          int ret = drmModeSetPlane(
              *cursorDrmFdPtr_, cursorPlaneId_, cursorCrtcId_, cursorFbId_, 0, x, y,
              cursorWidth_, cursorHeight_, // dest x, y, w, h
              0, 0, cursorWidth_ << 16,
              cursorHeight_ << 16); // src x, y, w, h (16.16 fixed point)

          if (ret == 0)
          {
            if (!cursorVisible_)
            {
              cursorVisible_ = true;
              OPENAUTO_LOG(info)
                  << "[FFmpegDrmVideoOutput] Cursor now visible on plane "
                  << cursorPlaneId_;
            }
          }
          else if (!cursorVisible_)
          {
            // Only log error once
            OPENAUTO_LOG(warning)
                << "[FFmpegDrmVideoOutput] Failed to set cursor plane: "
                << strerror(-ret);
          }
        }

        void FFmpegDrmVideoOutput::setCursorVisible(bool visible)
        {
          std::lock_guard<std::mutex> lock(cursorMutex_);

          if (!cursorInitialized_ || !cursorDrmFdPtr_ || *cursorDrmFdPtr_ < 0)
          {
            return;
          }

          if (visible && !cursorVisible_)
          {
            // Enable cursor plane at current position
            int ret = drmModeSetPlane(*cursorDrmFdPtr_, cursorPlaneId_, cursorCrtcId_,
                                      cursorFbId_, 0, cursorX_, cursorY_, cursorWidth_,
                                      cursorHeight_, 0, 0, cursorWidth_ << 16,
                                      cursorHeight_ << 16);
            if (ret == 0)
            {
              cursorVisible_ = true;
              OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Cursor shown";
            }
          }
          else if (!visible && cursorVisible_)
          {
            // Disable cursor plane by setting FB to 0
            drmModeSetPlane(*cursorDrmFdPtr_, cursorPlaneId_, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                            0, 0);
            cursorVisible_ = false;
            OPENAUTO_LOG(info) << "[FFmpegDrmVideoOutput] Cursor hidden";
          }
        }

      } // namespace projection
    } // namespace autoapp
  } // namespace openauto
} // namespace f1x

#endif // USE_FFMPEG_DRM
