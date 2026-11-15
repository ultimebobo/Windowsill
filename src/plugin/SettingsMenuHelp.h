// Draw inline guidance and attach a tooltip to the setting it describes.
#pragma once
#include "config/SettingPresentation.h"

namespace ws
{
struct SettingsMenuHelp
{
    void (*text)(const char*, const char*){};
    bool (*beginItemTooltip)(){};
    void (*endTooltip)(){};

    // Put the hint above the control and query its tooltip immediately after drawing the control.
    template <class DrawControl> bool Draw(const SettingPresentation& presentation, DrawControl drawControl) const
    {
        if (presentation.hint)
        {
            text(presentation.hint, nullptr);
        }
        const bool changed = drawControl();
        if (beginItemTooltip && endTooltip && beginItemTooltip())
        {
            text(presentation.tooltip, nullptr);
            endTooltip();
        }
        return changed;
    }
};
} // namespace ws
