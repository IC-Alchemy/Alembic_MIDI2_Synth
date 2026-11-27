#pragma once
#include "core/midi_clip.h"
#include "win/ui.h"

namespace alembic::win {
void drawClipVisuals(ui::Ui &ui, ui::Rect r, const MidiClip &clip,
                     double position);
}
