#pragma once

#include <cstdint>

#include "ime_uia.h"

// Pure state machine for the optimistic Chinese/English display prediction on
// a clean Shift release. All Windows timer/keyboard work stays in main.cpp;
// this file contains only state and deterministic transitions so it can be
// unit-tested without a desktop or UIA.
enum class ShiftPredictAction {
    None,
    Predict,
    SkipDisabled,
    SkipNotIBeam,
    SkipPending,
    SkipUnknownMode,
    SkipChord,
    SkipRecentUiaState,
};

struct ShiftPredictAttempt {
    ShiftPredictAction action = ShiftPredictAction::None;
    ImeMode predictedMode = ImeMode::Unknown;
};

enum class ShiftPredictOutcome {
    None,
    Confirmed,
    Rejected,
    RejectedDisabled,
    Timeout,
    TimeoutDisabled,
};

class ShiftPrediction {
public:
    static constexpr uint64_t kRecentUiaGuardMs = 50;
    static constexpr int kMaxConsecutiveMisses = 2;

    ImeMode confirmedMode() const { return confirmed_; }
    ImeMode predictedMode() const { return predicted_; }
    ImeMode effectiveMode() const { return predicted_ != ImeMode::Unknown ? predicted_ : confirmed_; }
    bool enabled() const { return enabled_; }
    int consecutiveMisses() const { return misses_; }
    bool chordDirty() const { return chordDirty_; }
    uint64_t lastStateTick() const { return lastStateTick_; }

    // Called at the start of a physical Shift press. A modifier or mouse button
    // already down at that moment makes the chord non-clean.
    void OnShiftDown(bool anotherModifierAlreadyDown) {
        chordDirty_ = anotherModifierAlreadyDown;
    }

    // Another key or a mouse button was used while Shift was held. Returns true
    // only on the clean -> dirty transition (for mouse logging in main.cpp).
    bool OnChordActivity() {
        if (chordDirty_) return false;
        chordDirty_ = true;
        return true;
    }

    // Ask whether a Shift release should start an optimistic prediction.
    // Precondition order matches the original main.cpp checks; only SkipChord
    // and SkipRecentUiaState are logged by the caller.
    ShiftPredictAttempt AttemptOnShiftRelease(uint64_t now, bool cursorIBeam) const {
        ShiftPredictAttempt result;
        if (!enabled_) result.action = ShiftPredictAction::SkipDisabled;
        else if (!cursorIBeam) result.action = ShiftPredictAction::SkipNotIBeam;
        else if (predicted_ != ImeMode::Unknown) result.action = ShiftPredictAction::SkipPending;
        else if (confirmed_ != ImeMode::Chinese && confirmed_ != ImeMode::English) {
            result.action = ShiftPredictAction::SkipUnknownMode;
        } else if (chordDirty_) result.action = ShiftPredictAction::SkipChord;
        else if (now >= lastStateTick_ && now - lastStateTick_ < kRecentUiaGuardMs) {
            result.action = ShiftPredictAction::SkipRecentUiaState;
        } else {
            result.action = ShiftPredictAction::Predict;
            result.predictedMode = (confirmed_ == ImeMode::Chinese) ? ImeMode::English : ImeMode::Chinese;
        }
        return result;
    }

    // Call only after the caller successfully armed its timeout timer.
    void CommitPrediction(ImeMode predictedMode) {
        if (predictedMode == ImeMode::Chinese || predictedMode == ImeMode::English) {
            predicted_ = predictedMode;
        }
    }

    // Actual mode reported by UIA. Confirms/rolls back a pending prediction and
    // updates the confirmed state; consecutive misses disable prediction.
    ShiftPredictOutcome OnImeState(ImeMode newMode, uint64_t now) {
        lastStateTick_ = now;
        ShiftPredictOutcome outcome = ShiftPredictOutcome::None;
        if (predicted_ != ImeMode::Unknown) {
            if (newMode == predicted_) {
                misses_ = 0;
                outcome = ShiftPredictOutcome::Confirmed;
            } else {
                ++misses_;
                if (misses_ >= kMaxConsecutiveMisses) {
                    enabled_ = false;
                    outcome = ShiftPredictOutcome::RejectedDisabled;
                } else {
                    outcome = ShiftPredictOutcome::Rejected;
                }
            }
            predicted_ = ImeMode::Unknown;
        } else {
            misses_ = 0;
        }
        confirmed_ = newMode;
        return outcome;
    }

    // Timeout callback from the caller's one-shot prediction timer.
    ShiftPredictOutcome OnTimeout() {
        if (predicted_ == ImeMode::Unknown) return ShiftPredictOutcome::None;
        ++misses_;
        ShiftPredictOutcome outcome;
        if (misses_ >= kMaxConsecutiveMisses) {
            enabled_ = false;
            outcome = ShiftPredictOutcome::TimeoutDisabled;
        } else {
            outcome = ShiftPredictOutcome::Timeout;
        }
        predicted_ = ImeMode::Unknown;
        return outcome;
    }

private:
    ImeMode confirmed_ = ImeMode::Unknown;
    ImeMode predicted_ = ImeMode::Unknown;
    bool enabled_ = true;
    int misses_ = 0;
    bool chordDirty_ = false;
    uint64_t lastStateTick_ = 0;
};
