#pragma once

namespace drc_cards {

inline constexpr const char* kGamePatch = R"ASM([CardViewsCode]
moduleMatches = 0xca6b9a52, 0x7467d6cf
.origin = codecave
_CardViewsLayout:
mflr r7
bl import.drc_cards.Layout
mtlr r7
li r7, 3
blr
_CardViewsPart:
mflr r9
bl import.drc_cards.Part
mtlr r9
lwz r9, 0x10(r30)
blr
_CardViewsCard:
mflr r6
bl import.drc_cards.Card
mtlr r6
lwz r6, 0x100(r31)
blr
_CardViewsActor:
lfs f23, 0xe4(r30)
mflr r9
bl import.drc_cards.Actor
mtlr r9
blr
_CardViewsSpeaker:
mflr r12
bl import.drc_talk.Speaker
mtlr r12
lwz r11, 0x84(r31)
blr
[ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x02630E08 = bla _CardViewsLayout
0x026311D4 = bla _CardViewsPart
0x02424874 = bla _CardViewsCard
0x02162724 = bla _CardViewsActor
0x0225D1E4 = bla _CardViewsSpeaker
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x02630EE4 = bla _CardViewsLayout
0x026312B0 = bla _CardViewsPart
0x02424950 = bla _CardViewsCard
0x02162738 = bla _CardViewsActor
0x0225D270 = bla _CardViewsSpeaker
)ASM";

float on_swap(bool on, float width, float height);
bool whole();

}
