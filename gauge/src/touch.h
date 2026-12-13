#pragma once

enum class TouchEvent { None, Tap, LongPress };

void touchBegin();
// Call often (every ~20 ms). Tap fires on release; LongPress after 1.2 s held.
TouchEvent touchPoll(int* x = nullptr, int* y = nullptr);
