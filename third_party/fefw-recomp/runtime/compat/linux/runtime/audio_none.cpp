// SPDX-License-Identifier: GPL-3.0-or-later
// A build without the graphics shell has no SDL, so no audio device: the callers fall back to the null sink.
#include <nxrt/audio_sink.h>

namespace nxrt::audio {
std::shared_ptr<AudioSink> make_xaudio2_sink() { return nullptr; }
std::vector<OutputDevice> list_output_devices() { return {}; }
}  // namespace nxrt::audio
