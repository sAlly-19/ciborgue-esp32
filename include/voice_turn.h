#pragma once

#include <stdint.h>

class VoiceConnectionTiming {
public:
    static constexpr uint32_t SlowMs = 2000;
    static constexpr uint32_t TimeoutMs = 8000;

    explicit VoiceConnectionTiming(uint32_t startedAt) : start(startedAt) {}

    uint32_t elapsed(uint32_t now) const { return now - start; }
    bool slow(uint32_t now) const { return elapsed(now) >= SlowMs; }
    bool expired(uint32_t now) const { return elapsed(now) >= TimeoutMs; }

private:
    uint32_t start;
};

class VoiceTurn {
public:
    enum Phase { Rest, Activation, Listening, Processing, Reply, Continuation };

    Phase phase() const { return current; }
    void enter(Phase next) { current = next; }

    void openContinuation(uint32_t endedAt) {
        replyEndedAt = endedAt;
        enter(Continuation);
    }

    bool acceptsSpeech(uint32_t startedAt, uint32_t window) const {
        return current == Continuation && uint32_t(startedAt - replyEndedAt) < window;
    }

    bool continuationExpired(uint32_t now, uint32_t window, bool pendingSpeech) const {
        return current == Continuation && uint32_t(now - replyEndedAt) >= window &&
               !pendingSpeech;
    }

    bool awaitingCapture(uint32_t now, uint32_t capturedThrough, uint32_t window) const {
        // Allow a block already in I2S RX to report an onset at the deadline.
        return uint32_t(now - replyEndedAt) < window + 100U &&
               int32_t(capturedThrough - (replyEndedAt + window)) < 0;
    }

private:
    Phase current = Rest;
    uint32_t replyEndedAt = 0;
};
