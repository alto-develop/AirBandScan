// Where live demodulated audio goes while a call is still being received
// (Icecast streaming). Called from the channel worker threads.
#pragma once

#include <cstddef>
#include <string>

class LiveAudioSink
{
public:
    virtual ~LiveAudioSink() = default;
    // audio: 8 kHz mono, already gated and scaled to +-1. rx + channelId identify the source.
    virtual void push(const std::string& rx, int channelId, double freqHz, const float* audio, size_t n) = 0;
    virtual void end(const std::string& rx, int channelId) = 0;
};
