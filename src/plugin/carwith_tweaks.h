#ifndef CARWITH_TWEAKS_H
#define CARWITH_TWEAKS_H

#include <X11/Xlib.h>

namespace carwith {

/*
 * Optional, opt-in vehicle data-value tweaks for the Tesla Atom 2026.2.11 QtCar.
 *
 * The settings UI writes the desired state to settings.conf. This class runs
 * in the QtCar process and only touches the native DataValues while the
 * corresponding switch is on. The original value of every entry it changes is
 * captured first and remembered in an X11 root property so it can be restored
 * after a plugin restart, when the switch is turned off, on uninstall, and via
 * the "undo all" button. Nothing here is enabled by default.
 */
class CarWithTweaks {
public:
    explicit CarWithTweaks(Display *dpy);
    ~CarWithTweaks();
    CarWithTweaks(const CarWithTweaks &) = delete;
    CarWithTweaks &operator=(const CarWithTweaks &) = delete;

    void tick();
    void restoreAll();
    void detach();

private:
    enum { kEntryCount = 10, kFeatureCount = 11, kPatchCount = 30 };
    enum { kOrigUnknown = 3, kOrigAbsent = 2 };
    struct BytePatch {
        const char *symbol;
        unsigned int offset;
        unsigned int length;
        const unsigned char *replacement;
        const unsigned char *expectedOrig;
        unsigned char original[8];
        unsigned char *address;
        int feature;
        bool available;
        bool active;
    };

    Display *d_;
    Atom atomOrig_ = None;
    Atom atomSettings_ = None;
    BytePatch patches_[kPatchCount];
    unsigned char orig_[kEntryCount];
    bool wanted_[kFeatureCount];
    bool havePrefs_ = false;
    unsigned long long lastPollMs_ = 0;

    void pollSettings();
    void applyAll();
    void restoreFeature(int feature);
    void loadOriginals();
    void saveOriginals();
    void applyPatch(int index, bool enable);
    void syncPatches();
};

} // namespace carwith

#endif /* CARWITH_TWEAKS_H */
