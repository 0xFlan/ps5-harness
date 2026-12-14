#pragma once

#include <cstddef>
#include <functional>
#include <string>

#include "ps5h/core.h"
#include "ps5h/paths.h"
#include "ps5h/policy.h"

namespace ps5h {

// Voice and vision input. Both tools read a file from the configured read
// roots, then send one bounded request to an OpenAI-compatible provider. They
// never record from a microphone or camera themselves; a recording or image
// file is the input on every platform, including the PS5.
struct MediaToolConfig {
  HttpFn http;
  EnvFn env;
  UrlPolicy policy;
  PathGuard read_guard;
  PathGuard write_guard;
  std::function<bool()> network_allowed;
  std::string base_url = "https://api.openai.com/v1";
  std::string vision_model = "gpt-4o-mini";
  std::string transcription_model = "whisper-1";
  std::string image_model = "gpt-image-2";
  std::string speech_model = "gpt-4o-mini-tts";
  std::string speech_voice = "alloy";
  std::string api_key_env = "PS5H_API_KEY";
  std::size_t max_audio_bytes = 25u * 1024u * 1024u;
  std::size_t max_image_bytes = 20u * 1024u * 1024u;
  std::size_t max_response_bytes = 24u * 1024u * 1024u;
  std::size_t max_generated_bytes = 16u * 1024u * 1024u;
  std::size_t max_speech_bytes = 16u * 1024u * 1024u;
};

// Adds media_transcribe, media_vision, image_generate and speech_generate. The
// input tools are read-only; the generators write one bounded file under
// write_guard. They are network tools, so the permission layer must allow
// network before the request is built or the provider key is read.
void register_media_tools(ToolRegistry& registry, const MediaToolConfig& config);

}  // namespace ps5h
