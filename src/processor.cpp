#include "processor.h"

namespace vsim {

Processor::Processor(ProcessorConfig config)
    : config_(config),
      channels_{{Channel(config_.filterWindows[0]), Channel(config_.filterWindows[1]),
                 Channel(config_.filterWindows[2])}} {}

void Processor::processFrame(const CanFrame& frame, std::int64_t nowUs) {
    ++stats_.received;

    // 1. Validate. A corrupted frame must never reach the alert logic.
    const DecodeResult result = decodeFrame(frame);
    switch (result.error) {
        case DecodeError::None: break;
        case DecodeError::BadChecksum: ++stats_.badChecksum; return;
        case DecodeError::WrongLength: ++stats_.wrongLength; return;
        case DecodeError::UnknownId:   ++stats_.unknownId; return;
    }
    const DecodedFrame& decoded = *result.frame;
    ++stats_.decoded;
    Channel& channel = channels_[indexOf(decoded.signal.type)];

    // 2. Rolling counter: each sensor adds 1 per frame, so the distance from
    // the expected value is the number of frames lost in between. uint8_t
    // arithmetic wraps exactly like the counter does (255 + 1 = 0).
    if (channel.haveCounter) {
        const auto expected = static_cast<std::uint8_t>(channel.lastCounter + 1);
        if (decoded.counter == channel.lastCounter) {
            ++stats_.duplicateFrames;
            return;  // same frame twice: ignore the copy
        }
        stats_.lostFrames += static_cast<std::uint8_t>(decoded.counter - expected);
    }
    channel.haveCounter = true;
    channel.lastCounter = decoded.counter;

    // 3. Latency: the sensor put its sampling time into the frame.
    latency_.record(elapsedUs32(decoded.timestampUs32, static_cast<std::uint32_t>(nowUs)));

    // 4. Filter.
    const double filtered = channel.filter.update(decoded.signal.value);
    channel.state.seen = true;
    channel.state.raw = decoded.signal.value;
    channel.state.filtered = filtered;
    channel.lastUpdateUs = nowUs;

    // 5. Alert on the filtered value, so a single noisy sample cannot raise it.
    const std::int64_t uptimeUs = nowUs - config_.startUs;
    if (const auto event = alerts_.update(decoded.signal.type, filtered, uptimeUs)) {
        channel.state.alert = event->transition == AlertTransition::Raised;
        if (channel.state.alert) {
            ++stats_.alertsRaised;
        } else {
            ++stats_.alertsCleared;
        }
        recentAlerts_.push_back(*event);
        if (recentAlerts_.size() > kMaxRecentAlerts) {
            recentAlerts_.pop_front();
        }
        if (onAlert_) {
            onAlert_(*event);
        }
    }

    if (onSignal_) {
        onSignal_(decoded.signal, filtered, uptimeUs);
    }
}

TelemetrySnapshot Processor::snapshot(std::int64_t nowUs, std::uint64_t busDropped) const {
    TelemetrySnapshot s;
    s.uptimeUs = nowUs - config_.startUs;
    for (std::size_t i = 0; i < kSignalTypeCount; ++i) {
        s.signals[i] = channels_[i].state;
        s.signals[i].stale = !channels_[i].state.seen || nowUs - channels_[i].lastUpdateUs > config_.staleAfterUs[i];
    }
    s.stats = stats_;
    s.busDropped = busDropped;
    s.latencyP50Us = latency_.percentile(50);
    s.latencyP99Us = latency_.percentile(99);
    s.latencyMaxUs = latency_.max();
    s.recentAlerts.assign(recentAlerts_.begin(), recentAlerts_.end());
    return s;
}

void Processor::run(CanBus& bus) {
    const auto period = std::chrono::duration_cast<std::chrono::microseconds>(config_.telemetryPeriod).count();
    std::int64_t nextTelemetryUs = nowMicros() + period;

    auto publishIfDue = [&](std::int64_t nowUs) {
        if (onTelemetry_ && nowUs >= nextTelemetryUs) {
            onTelemetry_(snapshot(nowUs, bus.dropped()));
            nextTelemetryUs = nowUs + period;
        }
    };

    for (;;) {
        // Short timeout: wake up regularly even when nothing arrives, so
        // telemetry (with the "stale" flags) keeps flowing.
        if (const auto frame = bus.receive(std::chrono::milliseconds(20))) {
            const std::int64_t nowUs = nowMicros();
            processFrame(*frame, nowUs);
            publishIfDue(nowUs);
            continue;
        }
        if (bus.closed()) {
            // Closed: no new frames can arrive. Handle anything that was
            // queued just before close(), then stop.
            while (const auto frame = bus.receive(std::chrono::milliseconds(0))) {
                processFrame(*frame, nowMicros());
            }
            break;
        }
        publishIfDue(nowMicros());
    }
    if (onTelemetry_) {
        onTelemetry_(snapshot(nowMicros(), bus.dropped()));  // final state
    }
}

}  // namespace vsim
