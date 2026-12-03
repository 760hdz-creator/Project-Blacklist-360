// Field of view setting (src/fov.cpp): degrees, horizontal; 75 is the game's own (nothing changes).
// Applied by the projection builder hook in src/camera_trace.cpp. Thread-safe.
#pragma once

void SetFovOverride(float degrees);
float FovOverride();
