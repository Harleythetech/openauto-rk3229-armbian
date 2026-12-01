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

#pragma once

#include <atomic>
#include <cstdint>

namespace f1x
{
    namespace openauto
    {
        namespace autoapp
        {
            namespace common
            {
                // Process-wide frame counters. The Qt render thread bumps the UI
                // counter from QQuickWindow::frameSwapped and the projection
                // thread bumps the video counter after each successful KMS
                // plane flip. UIBackend samples both once a second to show
                // live FPS in the debug readout.
                //
                // Header-only with a function-local singleton so the two
                // translation units share one instance without extra linking.
                class FrameCounter
                {
                public:
                    static FrameCounter &instance()
                    {
                        static FrameCounter counter;
                        return counter;
                    }

                    void addUiFrame()
                    {
                        uiFrames_.fetch_add(1, std::memory_order_relaxed);
                    }

                    void addVideoFrame()
                    {
                        videoFrames_.fetch_add(1, std::memory_order_relaxed);
                    }

                    std::uint64_t uiFrames() const
                    {
                        return uiFrames_.load(std::memory_order_relaxed);
                    }

                    std::uint64_t videoFrames() const
                    {
                        return videoFrames_.load(std::memory_order_relaxed);
                    }

                private:
                    FrameCounter() = default;

                    std::atomic<std::uint64_t> uiFrames_{0};
                    std::atomic<std::uint64_t> videoFrames_{0};
                };
            }
        }
    }
}
