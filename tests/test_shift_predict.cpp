#include "shift_predict.h"
#include "test_util.h"

#include <cstdio>

static ShiftPredictAttempt TryPredict(ShiftPrediction& state, uint64_t now, bool ibeam = true) {
    return state.AttemptOnShiftRelease(now, ibeam);
}

static void ConfirmInitial(ShiftPrediction& state, ImeMode mode, uint64_t now) {
    Check(state.OnImeState(mode, now) == ShiftPredictOutcome::None, "initial UIA state");
}

static void TestInitialState() {
    ShiftPrediction state;
    Check(state.enabled(), "initial: prediction enabled");
    Check(state.confirmedMode() == ImeMode::Unknown, "initial: confirmed unknown");
    Check(state.predictedMode() == ImeMode::Unknown, "initial: no prediction");
    Check(state.effectiveMode() == ImeMode::Unknown, "initial: effective unknown");
    Check(state.consecutiveMisses() == 0, "initial: zero misses");
    Check(!state.chordDirty(), "initial: Shift chord clean");
    Check(TryPredict(state, 1000).action == ShiftPredictAction::SkipUnknownMode,
          "initial: unknown mode skips prediction");
}

static void TestPredictAndConfirm() {
    ShiftPrediction state;
    ConfirmInitial(state, ImeMode::Chinese, 1000);
    Check(state.lastStateTick() == 1000, "confirmed: state tick recorded");
    state.OnShiftDown(false);
    Check(!state.chordDirty(), "clean Shift remains clean");

    ShiftPredictAttempt attempt = TryPredict(state, 1100);
    Check(attempt.action == ShiftPredictAction::Predict, "Chinese -> predict");
    Check(attempt.predictedMode == ImeMode::English, "Chinese -> predicts English");
    state.CommitPrediction(attempt.predictedMode);
    Check(state.confirmedMode() == ImeMode::Chinese, "prediction keeps confirmed Chinese");
    Check(state.predictedMode() == ImeMode::English, "prediction pending English");
    Check(state.effectiveMode() == ImeMode::English, "effective shows predicted English");
    Check(TryPredict(state, 1120).action == ShiftPredictAction::SkipPending,
          "pending prediction blocks another prediction");

    Check(state.OnImeState(ImeMode::English, 1180) == ShiftPredictOutcome::Confirmed,
          "UIA confirms Chinese -> English");
    Check(state.confirmedMode() == ImeMode::English, "confirmed becomes English");
    Check(state.predictedMode() == ImeMode::Unknown, "prediction cleared after confirm");
    Check(state.effectiveMode() == ImeMode::English, "effective follows confirmed");
    Check(state.consecutiveMisses() == 0, "confirm resets misses");

    state.OnShiftDown(false);
    attempt = TryPredict(state, 2000);
    Check(attempt.action == ShiftPredictAction::Predict, "English -> predict");
    Check(attempt.predictedMode == ImeMode::Chinese, "English -> predicts Chinese");
    state.CommitPrediction(attempt.predictedMode);
    Check(state.OnImeState(ImeMode::Chinese, 2065) == ShiftPredictOutcome::Confirmed,
          "UIA confirms English -> Chinese");
    Check(state.effectiveMode() == ImeMode::Chinese, "effective is Chinese after confirm");
}

static void TestSkipsAndCleanGesture() {
    ShiftPrediction state;
    ConfirmInitial(state, ImeMode::Chinese, 1000);
    state.OnShiftDown(false);
    Check(TryPredict(state, 2000, false).action == ShiftPredictAction::SkipNotIBeam,
          "non-IBeam cursor skips prediction");
    Check(!state.chordDirty(), "non-IBeam skip does not dirty chord");

    // lastStateTick is 1000; <50 ms is the UIA recency guard.
    Check(TryPredict(state, 1049).action == ShiftPredictAction::SkipRecentUiaState,
          "UIA update 49 ms ago skips prediction");
    Check(TryPredict(state, 1050).action == ShiftPredictAction::Predict,
          "UIA update 50 ms ago allows prediction");

    ShiftPrediction chord;
    ConfirmInitial(chord, ImeMode::Chinese, 1000);
    chord.OnShiftDown(true);
    Check(chord.chordDirty(), "modifier already down dirties chord");
    Check(TryPredict(chord, 2000).action == ShiftPredictAction::SkipChord,
          "modified Shift chord skips prediction");
    chord.OnShiftDown(false);
    Check(!chord.chordDirty(), "next clean Shift press clears chord");
    Check(TryPredict(chord, 2000).action == ShiftPredictAction::Predict,
          "clean Shift after chord can predict");

    ShiftPrediction activity;
    ConfirmInitial(activity, ImeMode::English, 1000);
    activity.OnShiftDown(false);
    Check(activity.OnChordActivity(), "first chord activity reports change");
    Check(!activity.OnChordActivity(), "repeated chord activity is idempotent");
    Check(activity.chordDirty(), "chord activity marks Shift dirty");
    Check(TryPredict(activity, 2000).action == ShiftPredictAction::SkipChord,
          "other key/mouse during Shift skips prediction");
    activity.OnShiftDown(false);
    Check(!activity.chordDirty(), "new Shift press after chord activity is clean");
}

static void TestRejectionAndDisable() {
    ShiftPrediction state;
    ConfirmInitial(state, ImeMode::Chinese, 1000);
    state.OnShiftDown(false);
    ShiftPredictAttempt attempt = TryPredict(state, 1100);
    state.CommitPrediction(attempt.predictedMode);
    Check(state.OnImeState(ImeMode::Chinese, 1180) == ShiftPredictOutcome::Rejected,
          "wrong UIA mode rejects prediction");
    Check(state.consecutiveMisses() == 1, "one rejection increments misses");
    Check(state.enabled(), "still enabled after one rejection");
    Check(state.predictedMode() == ImeMode::Unknown, "rejection clears prediction");
    Check(state.effectiveMode() == ImeMode::Chinese, "rejection rolls effective back");

    state.OnShiftDown(false);
    attempt = TryPredict(state, 2000);
    Check(attempt.action == ShiftPredictAction::Predict, "can retry after one rejection");
    state.CommitPrediction(attempt.predictedMode);
    Check(state.OnImeState(ImeMode::Chinese, 2080) == ShiftPredictOutcome::RejectedDisabled,
          "second consecutive rejection disables prediction");
    Check(state.consecutiveMisses() == 2, "two misses recorded");
    Check(!state.enabled(), "prediction disabled after two misses");
    Check(TryPredict(state, 3000).action == ShiftPredictAction::SkipDisabled,
          "disabled predictor always skips");
    Check(state.OnImeState(ImeMode::Chinese, 3100) == ShiftPredictOutcome::None,
          "normal UIA state after disable");
    Check(state.consecutiveMisses() == 0, "unrelated state resets miss streak");
    Check(!state.enabled(), "disabled stays disabled after miss reset");
    Check(TryPredict(state, 4000).action == ShiftPredictAction::SkipDisabled,
          "disabled predictor remains disabled");
}

static void TestTimeoutAndDisable() {
    ShiftPrediction state;
    ConfirmInitial(state, ImeMode::Chinese, 1000);
    state.OnShiftDown(false);
    ShiftPredictAttempt attempt = TryPredict(state, 1100);
    state.CommitPrediction(attempt.predictedMode);
    Check(state.OnTimeout() == ShiftPredictOutcome::Timeout, "timeout outcome");
    Check(state.consecutiveMisses() == 1, "timeout increments misses");
    Check(state.enabled(), "enabled after one timeout");
    Check(state.predictedMode() == ImeMode::Unknown, "timeout clears prediction");
    Check(state.effectiveMode() == ImeMode::Chinese, "timeout rolls effective back");
    Check(state.OnTimeout() == ShiftPredictOutcome::None, "timeout without pending is no-op");

    state.OnShiftDown(false);
    attempt = TryPredict(state, 2000);
    Check(attempt.action == ShiftPredictAction::Predict, "can retry after one timeout");
    state.CommitPrediction(attempt.predictedMode);
    Check(state.OnTimeout() == ShiftPredictOutcome::TimeoutDisabled,
          "second consecutive timeout disables");
    Check(state.consecutiveMisses() == 2, "two timeout misses recorded");
    Check(!state.enabled(), "prediction disabled after two timeouts");
    Check(state.effectiveMode() == ImeMode::Chinese, "effective remains confirmed");
}

static void TestFallbacksAndLocals() {
    ShiftPrediction state;
    ConfirmInitial(state, ImeMode::Chinese, 1000);
    state.CommitPrediction(ImeMode::Unknown);
    Check(state.predictedMode() == ImeMode::Unknown, "Unknown commit ignored");
    Check(state.effectiveMode() == ImeMode::Chinese, "effective unaffected by unknown commit");

    state.OnShiftDown(false);
    ShiftPredictAttempt attempt = TryPredict(state, 1100);
    state.CommitPrediction(attempt.predictedMode);
    Check(state.OnImeState(ImeMode::Chinese, 1180) == ShiftPredictOutcome::Rejected,
          "one miss before unrelated update");
    Check(state.consecutiveMisses() == 1, "miss recorded");
    Check(state.OnImeState(ImeMode::Chinese, 2000) == ShiftPredictOutcome::None,
          "unrelated UIA update");
    Check(state.consecutiveMisses() == 0, "unrelated update resets misses");
    Check(state.enabled(), "still enabled after reset");

    state.OnShiftDown(false);
    Check(TryPredict(state, 2030).action == ShiftPredictAction::SkipRecentUiaState,
          "recent UIA update blocks immediate retry");
    Check(TryPredict(state, 2050).action == ShiftPredictAction::Predict,
          "retry becomes available after 50 ms");
    state.CommitPrediction(ImeMode::English);
    Check(state.OnImeState(ImeMode::English, 2100) == ShiftPredictOutcome::Confirmed,
          "confirmation after prior miss");
    Check(state.consecutiveMisses() == 0, "confirmation resets miss count");
    Check(state.OnTimeout() == ShiftPredictOutcome::None, "late timeout after confirmation is no-op");
}

int main() {
    TestInitialState();
    TestPredictAndConfirm();
    TestSkipsAndCleanGesture();
    TestRejectionAndDisable();
    TestTimeoutAndDisable();
    TestFallbacksAndLocals();
    return FinishTests("shift_predict");
}
