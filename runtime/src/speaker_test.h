#pragma once
// Settings > Sound: a short sound from each speaker in turn, sent out the way the game's sound goes.

namespace speaker_test {

enum Speaker { kOver = -1, kWaits, kFrontLeft, kCentre, kFrontRight, kBackRight, kBackLeft, kBass, kLeft, kRight };

void start();
void stop();
int playing();  // a Speaker

}  // namespace speaker_test
