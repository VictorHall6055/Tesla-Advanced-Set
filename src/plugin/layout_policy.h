#ifndef CARWITH_LAYOUT_POLICY_H
#define CARWITH_LAYOUT_POLICY_H

#include "../common/carwith_protocol.h"
#include <stdint.h>

namespace carwith {

struct WindowState {
    bool active = false;
    bool settled = false;
    bool otherApp = false;
    bool screenActive = true;
    bool covered = false;
    bool allowed = true;
    bool reverseGearOrCam = false;
    bool parkAssist = false;
    bool blindSpot = false;
    bool driverAlert = false;
    bool voiceActive = false;
    bool dayMode = true;
    bool presented = false;
    bool wide = false;
    int gear = CW_GEAR_UNKNOWN;

    bool needsSplitYield() const {
        return parkAssist || driverAlert || blindSpot;
    }
};

enum class LayoutAction {
    Idle,
    Present,
    Shrink,
    Select,
    Dismiss
};

class LayoutPolicy {
    CarWithLayoutMode desiredLayout_ = CW_LAYOUT_SPLIT;
    bool rememberLayout_ = true;
    bool autoRestoreEnabled_ = true;
    int restoreDelaySec_ = 0;

    bool yieldedByReverse_ = false;
    CarWithLayoutMode layoutBeforeReverse_ = CW_LAYOUT_SPLIT;
    long long dGearEnteredMs_ = -1;
    bool reverseCountdownActive_ = false;
    int countdownRemainingSec_ = 0;

    bool wasActive_ = false;
    uint32_t reverseYieldCount_ = 0;
    uint32_t reverseRestoreCount_ = 0;
    bool presentFailed_ = false;
    bool pendingDismiss_ = false;

public:
    void configurePreferences(bool autoRestore, int delaySec, bool rememberLayout) {
        autoRestoreEnabled_ = autoRestore;
        if (delaySec < 0) delaySec = 0;
        if (delaySec > 10) delaySec = 10;
        restoreDelaySec_ = delaySec;
        rememberLayout_ = rememberLayout;
        if (!autoRestoreEnabled_) {
            yieldedByReverse_ = false;
            dGearEnteredMs_ = -1;
            reverseCountdownActive_ = false;
            countdownRemainingSec_ = 0;
        }
    }

    void seedSavedLayout(CarWithLayoutMode mode) {
        if (mode == CW_LAYOUT_SPLIT || mode == CW_LAYOUT_FULL) {
            desiredLayout_ = mode;
        }
    }

    CarWithLayoutMode desiredLayout() const { return desiredLayout_; }
    void clearPresentFailure() { presentFailed_ = false; }
    void markPresentFailed() {
        presentFailed_ = true;
        desiredLayout_ = CW_LAYOUT_SPLIT;
    }

    bool yieldedByReverse() const { return yieldedByReverse_; }
    bool countdownActive() const { return reverseCountdownActive_; }
    int countdownSec() const { return countdownRemainingSec_; }
    uint32_t reverseYieldCount() const { return reverseYieldCount_; }
    uint32_t reverseRestoreCount() const { return reverseRestoreCount_; }

    uint32_t buildFlags(const WindowState &s, bool multitouch) const {
        uint32_t f = 0;
        if (s.active) f |= CW_FLAG_ACTIVE;
        if (s.presented && s.wide) f |= CW_FLAG_FULLSCREEN;
        if (multitouch) f |= CW_FLAG_MULTITOUCH;
        if (yieldedByReverse_ || s.reverseGearOrCam) f |= CW_FLAG_REVERSE_YIELD;
        if (s.driverAlert) f |= CW_FLAG_ALERT_YIELD;
        if (s.parkAssist) f |= CW_FLAG_PARK_YIELD;
        if (s.blindSpot) f |= CW_FLAG_BLINDSPOT_YIELD;
        if (s.voiceActive) f |= CW_FLAG_VOICE_ACTIVE;
        if (s.dayMode) f |= CW_FLAG_DAY_MODE;
        if (reverseCountdownActive_) f |= CW_FLAG_COUNTDOWN_ACTIVE;
        if (s.covered) f |= CW_FLAG_HMI_BLOCKED;
        return f;
    }

    LayoutAction step(const WindowState &s, unsigned requestCode, long long nowMs) {
        LayoutAction act = LayoutAction::Idle;

        /* 1. Highest priority: Reverse gear or backup camera ALWAYS wins fullscreen immediately */
        if (s.gear == CW_GEAR_R || s.reverseGearOrCam) {
            reverseCountdownActive_ = false;
            countdownRemainingSec_ = 0;
            dGearEnteredMs_ = -1;
            if ((s.active || s.presented || wasActive_) && !yieldedByReverse_) {
                yieldedByReverse_ = true;
                layoutBeforeReverse_ = desiredLayout_;
                ++reverseYieldCount_;
            }
            wasActive_ = false;
            pendingDismiss_ = false;
            if (s.presented) return LayoutAction::Shrink;
            if (s.active) return LayoutAction::Dismiss;
            return LayoutAction::Idle;
        }

        /* 2. If user manually picked another app while yielded or active, never hijack foreground */
        if (s.otherApp) {
            yieldedByReverse_ = false;
            reverseCountdownActive_ = false;
            countdownRemainingSec_ = 0;
            dGearEnteredMs_ = -1;
            wasActive_ = false;
            pendingDismiss_ = false;
            if (s.presented) return LayoutAction::Shrink;
            return LayoutAction::Idle;
        }

        /* 3. Returning to Park cancels any pending D-gear auto-restore */
        if (s.gear == CW_GEAR_P && yieldedByReverse_) {
            yieldedByReverse_ = false;
            reverseCountdownActive_ = false;
            countdownRemainingSec_ = 0;
            dGearEnteredMs_ = -1;
        }

        /* 4. Handle D-gear auto-restore after Reverse yield */
        if (yieldedByReverse_ && !s.active && autoRestoreEnabled_ && s.allowed) {
            if (s.gear == CW_GEAR_D) {
                if (dGearEnteredMs_ < 0) dGearEnteredMs_ = nowMs;
                long long elapsed = nowMs - dGearEnteredMs_;
                long long targetMs = static_cast<long long>(restoreDelaySec_) * 1000LL;
                if (elapsed >= targetMs) {
                    yieldedByReverse_ = false;
                    reverseCountdownActive_ = false;
                    countdownRemainingSec_ = 0;
                    dGearEnteredMs_ = -1;
                    desiredLayout_ = layoutBeforeReverse_;
                    ++reverseRestoreCount_;
                    return LayoutAction::Select;
                } else {
                    reverseCountdownActive_ = true;
                    countdownRemainingSec_ = int((targetMs - elapsed + 999LL) / 1000LL);
                }
            } else {
                dGearEnteredMs_ = -1;
                reverseCountdownActive_ = false;
                countdownRemainingSec_ = 0;
            }
        }

        /* If CarWith is already open, clear reverse yield tracking */
        if (s.active) {
            yieldedByReverse_ = false;
            reverseCountdownActive_ = false;
            countdownRemainingSec_ = 0;
            dGearEnteredMs_ = -1;
        }

        /* 5. Track manual close while active */
        if (wasActive_ && !s.active && requestCode == CW_REQ_NONE) {
            wasActive_ = false;
            presentFailed_ = false;
            if (s.presented) return LayoutAction::Shrink;
            return LayoutAction::Idle;
        }

        /* 6. Apply explicit user requests from bottom capsule / plugin */
        if (requestCode == CW_REQ_DISMISS) {
            yieldedByReverse_ = false;
            reverseCountdownActive_ = false;
            if (s.presented) {
                pendingDismiss_ = true;
                return LayoutAction::Shrink;
            }
            pendingDismiss_ = false;
            return s.active ? LayoutAction::Dismiss : LayoutAction::Idle;
        } else if (requestCode == CW_REQ_OPEN) {
            pendingDismiss_ = false;
            if (!s.active && s.allowed) return LayoutAction::Select;
        } else if (requestCode == CW_REQ_FULLSCREEN) {
            pendingDismiss_ = false;
            desiredLayout_ = CW_LAYOUT_FULL;
            presentFailed_ = false;
        } else if (requestCode == CW_REQ_SPLIT) {
            pendingDismiss_ = false;
            desiredLayout_ = CW_LAYOUT_SPLIT;
        } else if (requestCode == CW_REQ_TOGGLE_SIZE) {
            pendingDismiss_ = false;
            desiredLayout_ = (desiredLayout_ == CW_LAYOUT_FULL || s.presented)
                ? CW_LAYOUT_SPLIT : CW_LAYOUT_FULL;
            presentFailed_ = false;
        }

        if (pendingDismiss_) {
            if (!s.active) {
                pendingDismiss_ = false;
                return LayoutAction::Idle;
            }
            if (s.presented) return LayoutAction::Shrink;
            pendingDismiss_ = false;
            return LayoutAction::Dismiss;
        }

        /* Reset layout to split on re-open if rememberLayout is disabled */
        if (!wasActive_ && s.active && !rememberLayout_) {
            desiredLayout_ = CW_LAYOUT_SPLIT;
        }
        wasActive_ = s.active;

        /* 7. Enforce priority overlay & split/fullscreen policy while active */
        if (!s.active || !s.allowed || !s.screenActive || s.covered) {
            if (s.presented) return LayoutAction::Shrink;
            return LayoutAction::Idle;
        }

        if (s.needsSplitYield()) {
            if (s.presented) return LayoutAction::Shrink;
            return LayoutAction::Idle;
        }

        if (s.settled) {
            if (desiredLayout_ == CW_LAYOUT_FULL && !presentFailed_) {
                if (!s.presented) act = LayoutAction::Present;
            } else {
                if (s.presented || s.wide) act = LayoutAction::Shrink;
            }
        }
        return act;
    }
};

} // namespace carwith

#endif /* CARWITH_LAYOUT_POLICY_H */
