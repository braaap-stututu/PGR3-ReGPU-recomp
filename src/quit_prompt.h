#pragma once
// The quit box: "Quit to desktop?" in a small window over the game, opened with F4 or by holding BACK + START
// (src/quit_prompt.cpp).
#include <cstdint>

// From ReadPad, for every pad state the game reads (pad, wheel and keyboard merged): watches for the buttons that
// open the box and, while it is open, answers it with them. True: the box has the input, hand the game a neutral
// pad. False: `buttons` goes to the game, without those still held from answering the box.
bool QuitPromptInput(uint32_t user, uint16_t& buttons);
