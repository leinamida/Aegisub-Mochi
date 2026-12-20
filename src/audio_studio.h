#pragma once

namespace agi { struct Context; }
class AudioTimingController;

namespace studio::audio {
// Safe for a null controller. Manual karaoke edits require their own guard.
bool HasPending(AudioTimingController *timing);
void PlayBoundary(agi::Context *c, int ms);
void FinishDrag(AudioTimingController *timing);
void NudgeEnd(agi::Context *c, int direction);
}
