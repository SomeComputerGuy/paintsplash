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
_CardViewsRowScrolls:
mflr r9
bl import.drc_cards.RowCards
mtlr r9
cmpw r6, r5
blr
_CardViewsRowPiles:
mflr r9
bl import.drc_cards.RowCards
mtlr r9
addi r5, r5, 1
cmpw r8, r5
blr
_CardViewsRowMiddle:
mflr r9
bl import.drc_cards.RowCards
mtlr r9
cmpw r27, r5
blr
_CardViewsRowDealt:
mflr r9
bl import.drc_cards.RowCards
mtlr r9
cmpw r0, r5
blr
_CardViewsRowAdded:
mflr r9
bl import.drc_cards.RowCards
mtlr r9
cmpw r3, r5
blr
_CardViewsMoveFrame:
mflr r9
bl import.drc_cards.MoveFrame
mtlr r9
lwz r4, 0x5c(r31)
blr
_CardViewsPutFrameBack:
mflr r9
bl import.drc_cards.PutFrameBack
mtlr r9
lfs f31, 0x38(r1)
blr
[ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x02630E08 = bla _CardViewsLayout
0x026311D4 = bla _CardViewsPart
0x02424874 = bla _CardViewsCard
0x02162724 = bla _CardViewsActor
0x0225D1E4 = bla _CardViewsSpeaker
0x024274B0 = bla _CardViewsRowScrolls
0x02427A54 = bla _CardViewsRowPiles
0x02426D5C = bla _CardViewsRowMiddle
0x0242CA68 = bla _CardViewsRowDealt
0x0242CBA8 = bla _CardViewsRowAdded
0x0242115C = bla import.drc_cards.StatusFloor
0x024200A8 = bla import.drc_cards.StatusRows
0x024201CC = li r4, 15
0x0241A0F8 = mflr r12
0x0241A0FC = bla import.drc_cards.ItemRows
0x0241A100 = mtlr r12
0x0241A104 = blr
0x02636D98 = mflr r12
0x02636D9C = bla import.drc_cards.Drag
0x02636DA0 = mtlr r12
0x02636DA4 = blr
0x025E9EA0 = mflr r9
0x025E9EA4 = b 0x025E9EE0
0x025E9F30 = bla import.drc_cards.Window
0x025EA828 = bla import.drc_talk.TailScene
0x025EA834 = bla import.drc_talk.TailTarget
0x025ECFF0 = bla import.drc_cards.Choice
0x025EDD68 = bla import.drc_cards.ChoiceTouch
0x0241B5B0 = bla import.drc_cards.Hologram
0x0238C9B0 = bla import.drc_cards.Pose
0x02635964 = bla import.drc_cards.TvPicture
0x02184820 = bla import.drc_cards.Enemies
0x02184824 = b 0x0218489C
0x0242B5D4 = bla _CardViewsMoveFrame
0x0242B860 = bla _CardViewsPutFrameBack
0x02635110 = bla import.drc_talk.PartScene
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x02630EE4 = bla _CardViewsLayout
0x026312B0 = bla _CardViewsPart
0x02424950 = bla _CardViewsCard
0x02162738 = bla _CardViewsActor
0x0225D270 = bla _CardViewsSpeaker
0x0242758C = bla _CardViewsRowScrolls
0x02427B30 = bla _CardViewsRowPiles
0x02426E38 = bla _CardViewsRowMiddle
0x0242CB44 = bla _CardViewsRowDealt
0x0242CC84 = bla _CardViewsRowAdded
0x02421238 = bla import.drc_cards.StatusFloor
0x02420184 = bla import.drc_cards.StatusRows
0x024202A8 = li r4, 15
0x0241A1D4 = mflr r12
0x0241A1D8 = bla import.drc_cards.ItemRows
0x0241A1DC = mtlr r12
0x0241A1E0 = blr
0x02636E74 = mflr r12
0x02636E78 = bla import.drc_cards.Drag
0x02636E7C = mtlr r12
0x02636E80 = blr
0x025E9F7C = mflr r9
0x025E9F80 = b 0x025E9FBC
0x025EA00C = bla import.drc_cards.Window
0x025EA904 = bla import.drc_talk.TailScene
0x025EA910 = bla import.drc_talk.TailTarget
0x025ED0CC = bla import.drc_cards.Choice
0x025EDE44 = bla import.drc_cards.ChoiceTouch
0x0241B68C = bla import.drc_cards.Hologram
0x0238CA8C = bla import.drc_cards.Pose
0x02635A40 = bla import.drc_cards.TvPicture
0x02184834 = bla import.drc_cards.Enemies
0x02184838 = b 0x021848B0
0x0242B6B0 = bla _CardViewsMoveFrame
0x0242B93C = bla _CardViewsPutFrameBack
0x026351EC = bla import.drc_talk.PartScene
)ASM";

float on_swap(bool on, float width, float height);
bool whole();
bool one_picture();

}
