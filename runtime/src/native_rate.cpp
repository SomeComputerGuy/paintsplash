#include "native_rate.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "fast_scene.h"
#include "release.h"
#include "runtime.h"
#include "savestate.h"

namespace native_rate {
namespace {
struct Code {
    uint32_t usa;
    const char* text;
};
const Code kSites[] = {
    {0x0211A5F0, "b _NativeRateFirst"}, {0x0211A71C, "b _NativeRateLast"}, {0x02116288, "b _NativeRateScriptStep"},
    {0x0228DBE4, "bla import.paintsplash.NativeRateItemMeets"}, {0x022604C8, "bla import.paintsplash.NativeRateItemDecides"},
    {0x0228D3E4, "bla import.paintsplash.NativeRateMarioMeets"}, {0x0228D518, "bla import.paintsplash.NativeRateMarioMeetsThing"}, {0x0228D5DC, "bla import.paintsplash.NativeRateMarioMoves"},
    {0x022A66C4, "bla import.paintsplash.NativeRateSandCatches"},
    {0x02329000, "bla import.paintsplash.NativeRateRunGround"}, {0x02328CC8, "bla import.paintsplash.NativeRateRunGround"},
    {0x0225FA84, "bla import.paintsplash.NativeRateStateWaits"},
    {0x023288B8, "bla import.paintsplash.NativeRateRunSpeed"}, {0x023288E0, "bla import.paintsplash.NativeRateRunSpeedSet"},
    {0x0232AF00, "bla import.paintsplash.NativeRateAirSpeed"}, {0x0232AF5C, "bla import.paintsplash.NativeRateAirSpeed"}, {0x023355A8, "bla import.paintsplash.NativeRateAirStops"},
    {0x02330514, "bla import.paintsplash.NativeRateSlopeStops"}, {0x023344C8, "bla import.paintsplash.NativeRateSlopeBegins"}, {0x0232F514, "bla import.paintsplash.NativeRateSlopeTime"}, {0x0232F7DC, "bla import.paintsplash.NativeRateRunGround"}, {0x0232A29C, "bla import.paintsplash.NativeRateAtEdge"}, {0x023346E8, "bla import.paintsplash.NativeRateAtEdge"}, {0x02329044, "bla import.paintsplash.NativeRateWalkWaits"}, {0x023290A0, "bla import.paintsplash.NativeRateWalkWaits"},
    {0x0231D184, "bla import.paintsplash.NativeRateMarioStopped"}, {0x0231D22C, "bla import.paintsplash.NativeRateMarioWay"}, {0x0231C8B0, "bla import.paintsplash.NativeRateAdd_31_31_11"}, {0x02321380, "bla import.paintsplash.NativeRateAdd_1_1_0"},
    {0x02280224, "bla import.paintsplash.NativeRateItemFloor"}, {0x0228DAB8, "bla import.paintsplash.NativeRateFigureMeets"},
    {0x022C42C8, "bla import.paintsplash.NativeRateItemBorn"},
    {0x02415DD0, "bla import.paintsplash.NativeRateUp_0_12"},
    {0x02415E60, "bla import.paintsplash.NativeRateUp_0_12"},
    {0x0243B528, "bla import.paintsplash.NativeRateDown_12_7"},
    {0x0243BC20, "bla import.paintsplash.NativeRateDownCarryTest_6_6"},
    {0x025175E0, "bla import.paintsplash.NativeRateHeldMoves"},
    {0x02121E44, "bla import.paintsplash.NativeRateButtonEntries"}, {0x021BDC14, "bla import.paintsplash.NativeRateCount_10_13_7"}, {0x0231C6F8, "bla import.paintsplash.NativeRateCount_12_11_30"},
    {0x02666774, "bla import.paintsplash.NativeRateWholeTicks_0_0_31"}, {0x0229DEF4, "bla import.paintsplash.NativeRateWholeTicks_13_0_1"},
    {0x025E3068, "bla import.paintsplash.NativeRateStep"}, {0x025E3128, "bla import.paintsplash.NativeRateStepDone"},
    {0x0253D040, "bla import.paintsplash.NativeRateFieldSpeed"},
    {0x02333B48, "bla import.paintsplash.NativeRateRise"},
    {0x02126160, "bla import.paintsplash.NativeRateTiltUp"}, {0x0213080C, "bla import.paintsplash.NativeRateDown_7_12"},
    {0x02130948, "bla import.paintsplash.NativeRateDownTest_11_11"}, {0x02152C74, "bla import.paintsplash.NativeRateDown_0_12"},
    {0x02155110, "bla import.paintsplash.NativeRateDownTest_7_7"}, {0x02159F78, "bla import.paintsplash.NativeRateDown_0_12"},
    {0x0215A17C, "bla import.paintsplash.NativeRateDownTest_9_9"}, {0x0217C74C, "bla import.paintsplash.NativeRateAdd_10_8_30"},
    {0x0217D454, "bla import.paintsplash.NativeRateAddInt_0_4_3"},
    {0x0217D590, "bla import.paintsplash.NativeRateDown_0_6"}, {0x0217D9A8, "bla import.paintsplash.NativeRateAdd_10_8_30"},
    {0x0217EA24, "bla import.paintsplash.NativeRateAdd_12_9_10"}, {0x0217F0C0, "bla import.paintsplash.NativeRateDownTest_10_10"},
    {0x0217F144, "bla import.paintsplash.NativeRateUp_0_12"}, {0x0217F1F4, "bla import.paintsplash.NativeRateUp_0_12"},
    {0x0217F8A8, "bla import.paintsplash.NativeRateAdd_11_13_31"}, {0x0217F8FC, "bla import.paintsplash.NativeRateAdd_3_12_31"},
    {0x02184C20, "bla import.paintsplash.NativeRateDown_9_9"},
    {0x02184C34, "bla import.paintsplash.NativeRateDown_8_6"}, {0x02184D30, "bla import.paintsplash.NativeRateAdd_9_0_31"},
    {0x02196330, "bla import.paintsplash.NativeRateAdd_8_10_13"}, {0x0219BC88, "bla import.paintsplash.NativeRateFall_13_11_13_12"},
    {0x0219D718, "bla import.paintsplash.NativeRateFall_0_11_8_12"}, {0x021A4A10, "bla import.paintsplash.NativeRateAdd_7_8_31"},
    {0x021A4A64, "bla import.paintsplash.NativeRateAdd_13_9_31"}, {0x021A4ABC, "bla import.paintsplash.NativeRateAdd_11_0_31"},
    {0x021A4B10, "bla import.paintsplash.NativeRateAdd_10_6_31"}, {0x021A4B64, "bla import.paintsplash.NativeRateAdd_10_7_31"},
    {0x021A4BB8, "bla import.paintsplash.NativeRateAdd_9_8_31"}, {0x021A58A4, "bla import.paintsplash.NativeRateAddInt_0_4_3"},
    {0x021A58B4, "bla import.paintsplash.NativeRateDown_12_12"},
    {0x021A8A94, "bla import.paintsplash.NativeRateAdd_8_10_13"}, {0x021BDEC4, "bla import.paintsplash.NativeRateAdd_0_0_24"},
    {0x02244A04, "bla import.paintsplash.NativeRateSmooth_13_12_8_13_31_48"}, {0x02244A08, "bla import.paintsplash.NativeRateSmooth_11_10_8_11_31_44"},
    {0x02244ABC, "bla import.paintsplash.NativeRateSmooth_13_12_8_13_31_48"}, {0x02244AC0, "bla import.paintsplash.NativeRateSmooth_11_10_8_11_31_44"},
    {0x0223A1D4, "bla import.paintsplash.NativeRateUp_12_12"}, {0x0224BBBC, "bla import.paintsplash.NativeRateDownCarryTest_12_12"},
    {0x0229E580, "bla import.paintsplash.NativeRateAddFirst_30_8_9_30_80"}, {0x0229E5AC, "bla import.paintsplash.NativeRateSubFirst_30_8_11_30_80"},
    {0x02260024, "bla import.paintsplash.NativeRateHits_10_10"}, {0x0227E1C4, "bla import.paintsplash.NativeRateHits_0_5"},
    {0x0227EFDC, "bla import.paintsplash.NativeRateHits_7_12"}, {0x0227EEE4, "bla import.paintsplash.NativeRateHitNormal"},
    {0x022A7DDC, "bla import.paintsplash.NativeRateSlowAfter_9_10"},
    {0x022A8248, "bla import.paintsplash.NativeRateDampFirst_31_31_0_31_20"}, {0x022A8334, "bla import.paintsplash.NativeRateSmooth_1_12_30_9_31_28"},
    {0x022A8338, "bla import.paintsplash.NativeRateSmooth_10_13_30_10_31_32"}, {0x022ABC48, "bla import.paintsplash.NativeRateWaysGoOn"},
    {0x022ABC70, "bla import.paintsplash.NativeRateWaysKept"},
    {0x022A8ED4, "bla import.paintsplash.NativeRateWay"},
    {0x022AC74C, "bla import.paintsplash.NativeRateWayOf_9_1_30"}, {0x022AC7BC, "bla import.paintsplash.NativeRateWayOf_9_1_30"},
    {0x022AC818, "bla import.paintsplash.NativeRateWayOf_9_1_30"}, {0x022AC948, "bla import.paintsplash.NativeRateWayOf_9_8_10"},
    {0x022AD82C, "bla import.paintsplash.NativeRateWindTakenBack"},
    {0x022AD9E4, "bla import.paintsplash.NativeRateWind"}, {0x022ADB1C, "bla import.paintsplash.NativeRateWindPushes"},
    {0x022ADE0C, "bla import.paintsplash.NativeRateWindGoesOn"},
    {0x022A7CB8, "bla import.paintsplash.NativeRateSlowingTicks"}, {0x022A81C4, "bla import.paintsplash.NativeRateStillGoes"},
    {0x022A8234, "bla import.paintsplash.NativeRateStillGoes"}, {0x022A82A0, "bla import.paintsplash.NativeRatePotWay"},
    {0x022ABC18, "bla import.paintsplash.NativeRateWholeWay"}, {0x022ABC1C, "bla import.paintsplash.NativeRateWaySlot"},
    {0x022AC66C, "bla import.paintsplash.NativeRateStepFirst_30_6"}, {0x022AC8F8, "bla import.paintsplash.NativeRateStepFirst_12_6"},
    {0x0229E6C0, "bla import.paintsplash.NativeRateRideWay_12_11"}, {0x0229E710, "bla import.paintsplash.NativeRateRideWay_12_13"},
    {0x0229E718, "bla import.paintsplash.NativeRateRideX"}, {0x0229E71C, "bla import.paintsplash.NativeRateRideZ"},
    {0x023168B4, "bla import.paintsplash.NativeRateNearlyThere"}, {0x02316944, "bla import.paintsplash.NativeRateNearlyThere"},
    {0x02319F64, "bla import.paintsplash.NativeRateArrives"}, {0x0231A03C, "bla import.paintsplash.NativeRateNotAbove_1_0"},
    {0x0232AF04, "bla import.paintsplash.NativeRateFasterThanJump"}, {0x0232AF38, "bla import.paintsplash.NativeRateSub_8_31_12"},
    {0x022A64F8, "bla import.paintsplash.NativeRateWholeStepSpeed"}, {0x02319138, "bla import.paintsplash.NativeRatePartnerFar"},
    {0x0229A0B0, "bla import.paintsplash.NativeRateSlowingKeptBack"}, {0x0229A0F0, "bla import.paintsplash.NativeRateSlowingKept"},
    {0x0229A098, "bla import.paintsplash.NativeRateSlowingBack"}, {0x0229A0D4, "bla import.paintsplash.NativeRateSlowingOn"},
    {0x022AF468, "bla import.paintsplash.NativeRateDown_10_10"}, {0x022AF4CC, "bla import.paintsplash.NativeRateAdd_13_13_0"},
    {0x022C1F4C, "bla import.paintsplash.NativeRateUp_11_11"},
    {0x022C1FF4, "bla import.paintsplash.NativeRateUp_10_10"}, {0x022C4640, "bla import.paintsplash.NativeRateDown_12_12"},
    {0x0230DBC8, "bla import.paintsplash.NativeRateFlagFalls"}, {0x023103B0, "bla import.paintsplash.NativeRateCutoutUp"},
    {0x02310634, "bla import.paintsplash.NativeRateCutoutDown"},
    {0x02311154, "bla import.paintsplash.NativeRateAdd_1_1_12"}, {0x023111C0, "bla import.paintsplash.NativeRateAdd_1_1_11"},
    {0x02311930, "bla import.paintsplash.NativeRateSinks"}, {0x02311944, "bla import.paintsplash.NativeRateSub_1_1_30"},
    {0x02311968, "bla import.paintsplash.NativeRateSub_1_1_30"},
    {0x02313B54, "bla import.paintsplash.NativeRateUp_11_11"}, {0x02316364, "bla import.paintsplash.NativeRatePushApart"},
    {0x023157F4, "bla import.paintsplash.NativeRatePartnerStep"}, {0x02316450, "bla import.paintsplash.NativeRatePartnerStands"},
    {0x023168C4, "bla import.paintsplash.NativeRateSmooth_7_0_13_7_31_4108"},
    {0x023175CC, "bla import.paintsplash.NativeRateUp_0_12"},
    {0x02319244, "bla import.paintsplash.NativeRateUpOnce_10_10_3_0"}, {0x02319F50, "bla import.paintsplash.NativeRatePart_30_1"},
    {0x0231BE54, "bla import.paintsplash.NativeRateDown_4_4"}, {0x02326B38, "bla import.paintsplash.NativeRateAdd_13_13_0"},
    {0x0232A2AC, "bla import.paintsplash.NativeRateEdgeTime"}, {0x0232B390, "bla import.paintsplash.NativeRateUpOnce_12_12_31_2664"},
    {0x0232E8FC, "bla import.paintsplash.NativeRateAdd_13_13_30"}, {0x0232E978, "bla import.paintsplash.NativeRateAdd_13_13_30"},
    {0x0232E9D8, "bla import.paintsplash.NativeRateAdd_13_13_30"}, {0x0232EA00, "bla import.paintsplash.NativeRateAdd_13_13_30"},
    {0x023310BC, "bla import.paintsplash.NativeRateSmooth_12_9_0_10"}, {0x023312C4, "bla import.paintsplash.NativeRateSmooth_12_9_0_10"},
    {0x02331320, "bla import.paintsplash.NativeRateSmooth_12_9_0_10"}, {0x023695A8, "bla import.paintsplash.NativeRateSmooth_9_8_31_0_31_176"},
    {0x02352048, "bla import.paintsplash.NativeRateAnimeTurn"}, {0x023520A0, "bla import.paintsplash.NativeRateAnimeStep_13_8"},
    {0x023520E4, "bla import.paintsplash.NativeRateAnimeNoClock"}, {0x02352134, "bla import.paintsplash.NativeRateAnimeActorStep"},
    {0x0235214C, "bla import.paintsplash.NativeRateAnimeStep_0_10"},
    {0x02352138, "bla import.paintsplash.NativeRateLoopedOver"}, {0x02352154, "bla import.paintsplash.NativeRateLoopedOver"},
    {0x02352194, "bla import.paintsplash.NativeRateMovementBegun"}, {0x0235228C, "bla import.paintsplash.NativeRateMovementOver"}, {0x02352290, "bla import.paintsplash.NativeRateMovementLooped"},
    {0x0236DE74, "bla import.paintsplash.NativeRateAddPart_9_13_8_12"},
    {0x023FD758, "bla import.paintsplash.NativeRatePaintSpreads"}, {0x023FD870, "bla import.paintsplash.NativeRateSmooth_10_6_31_9_31_0"},
    {0x024036F8, "bla import.paintsplash.NativeRateUp_0_9"}, {0x02415D28, "bla import.paintsplash.NativeRateAdd_11_10_30"},
    {0x02415EA8, "bla import.paintsplash.NativeRateDownTest_6_6"}, {0x02415F40, "bla import.paintsplash.NativeRateAdd_12_11_30"},
    {0x0241A174, "bla import.paintsplash.NativeRateAdd_11_13_31"}, {0x0241E260, "bla import.paintsplash.NativeRateAdd_8_10_13"},
    {0x0241FF88, "bla import.paintsplash.NativeRateAdd_8_10_13"}, {0x02422AB4, "bla import.paintsplash.NativeRateAdd_12_0_30"},
    {0x02424420, "bla import.paintsplash.NativeRateAdd_3_9_31"}, {0x02424480, "bla import.paintsplash.NativeRateAdd_8_11_31"},
    {0x02424518, "bla import.paintsplash.NativeRateAdd_12_7_31"}, {0x024245B8, "bla import.paintsplash.NativeRateAdd_0_8_31"},
    {0x02424610, "bla import.paintsplash.NativeRateAdd_13_10_31"}, {0x02424668, "bla import.paintsplash.NativeRateAdd_7_12_31"},
    {0x024246C0, "bla import.paintsplash.NativeRateAdd_12_7_31"}, {0x02424718, "bla import.paintsplash.NativeRateAdd_3_9_31"},
    {0x02425C70, "bla import.paintsplash.NativeRateTouches"},
    {0x02429D2C, "bla import.paintsplash.NativeRateUp_11_11"}, {0x0242ABF4, "bla import.paintsplash.NativeRateAdd_3_13_31"},
    {0x0242C1E4, "bla import.paintsplash.NativeRateDownTest_8_8"}, {0x02430694, "bla import.paintsplash.NativeRateUp_5_5"},
    {0x02430D50, "bla import.paintsplash.NativeRateAdd_10_10_7"}, {0x02430D54, "bla import.paintsplash.NativeRateFall_6_8_13_10"},
    {0x02516BBC, "bla import.paintsplash.NativeRatePlaceBefore"}, {0x02516C48, "bla import.paintsplash.NativeRateOtherPlaceBefore"},
    {0x0243EC4C, "bla import.paintsplash.NativeRateSub_0_13_0"}, {0x025E41F4, "bla import.paintsplash.NativeRateAdd_12_10_13"},
    {0x025E9B80, "bla import.paintsplash.NativeRateDown_8_6"}, {0x025E9DD0, "bla import.paintsplash.NativeRateDownTest_12_12"},
    {0x025E96A8, "bla import.paintsplash.NativeRateLetters"}, {0x025E9AB8, "bla import.paintsplash.NativeRateAdd_11_11_0"},
    {0x025E9E00, "bla import.paintsplash.NativeRateDownTest_7_7"}, {0x025FACB0, "bla import.paintsplash.NativeRateUp_4_4"},
    {0x025FAEB0, "bla import.paintsplash.NativeRateAdd_13_9_30"}, {0x025FAF08, "bla import.paintsplash.NativeRateAdd_11_10_30"},
    {0x025FAF60, "bla import.paintsplash.NativeRateAdd_3_11_30"}, {0x025FB38C, "bla import.paintsplash.NativeRateAdd_9_12_29"},
    {0x025FB7B8, "bla import.paintsplash.NativeRateAdd_8_13_30"}, {0x02602BCC, "bla import.paintsplash.NativeRateAdd_0_8_31"},
    {0x02602C20, "bla import.paintsplash.NativeRateAdd_8_12_31"}, {0x02602C94, "bla import.paintsplash.NativeRateUp_7_7"},
    {0x026048CC, "bla import.paintsplash.NativeRateDownTest_10_10"},
    {0x02605900, "bla import.paintsplash.NativeRateAdd_12_0_12"}, {0x026069CC, "bla import.paintsplash.NativeRateDown_10_5"},
    {0x02606A1C, "bla import.paintsplash.NativeRateAdd_12_10_0"}, {0x026086CC, "bla import.paintsplash.NativeRateDownTest_11_11"},
    {0x0260A3F8, "bla import.paintsplash.NativeRateAdd_10_0_31"}, {0x0260A458, "bla import.paintsplash.NativeRateAdd_11_10_31"},
    {0x0260A7B8, "bla import.paintsplash.NativeRateDown_12_9"}, {0x0260AA68, "bla import.paintsplash.NativeRateDown_6_5"},
    {0x02611590, "bla import.paintsplash.NativeRateAdd_13_8_12"},
    {0x02612534, "bla import.paintsplash.NativeRateAdd_12_7_30"}, {0x02614688, "bla import.paintsplash.NativeRateAdd_8_10_13"},
    {0x0261A048, "bla import.paintsplash.NativeRateAdd_11_7_12"}, {0x0261B82C, "bla import.paintsplash.NativeRateAdd_13_11_10"},
    {0x026212B8, "bla import.paintsplash.NativeRateAdd_0_12_31"}, {0x02621310, "bla import.paintsplash.NativeRateAdd_3_0_31"},
    {0x02621444, "bla import.paintsplash.NativeRateDown_12_9"}, {0x0262162C, "bla import.paintsplash.NativeRateAdd_7_10_31"},
    {0x02621690, "bla import.paintsplash.NativeRateAdd_8_11_31"}, {0x02624660, "bla import.paintsplash.NativeRateAdd_12_6_31"},
    {0x026246D8, "bla import.paintsplash.NativeRateAdd_3_7_31"}, {0x026247E0, "bla import.paintsplash.NativeRateDown_10_10"},
    {0x02625128, "bla import.paintsplash.NativeRateAdd_8_10_13"}, {0x0262B2D4, "bla import.paintsplash.NativeRateAdd_10_9_28"},
    {0x0262B32C, "bla import.paintsplash.NativeRateAdd_13_10_28"}, {0x0262B384, "bla import.paintsplash.NativeRateAdd_12_11_28"},
    {0x0262B5D8, "bla import.paintsplash.NativeRateAdd_3_13_31"}, {0x0262C0B0, "bla import.paintsplash.NativeRateAdd_8_10_13"},
    {0x0229C864, "bla import.paintsplash.NativeRateSmoothStep_11_9_10_12_30_36"},
    {0x0229C8BC, "bla import.paintsplash.NativeRateSmoothStep_11_9_10_12_30_36"},
    {0x0229E5E4, "bla import.paintsplash.NativeRateRideDirection"},
    {0x0229EDEC, "bla import.paintsplash.NativeRateRideJumps"}, {0x0229EE40, "bla import.paintsplash.NativeRateRideJumps"}, {0x0229EE60, "bla import.paintsplash.NativeRateRideJumps"},
    {0x0229F0F0, "bla import.paintsplash.NativeRateSmoothStep_12_11_8_6_30_48"},
    {0x0229F268, "bla import.paintsplash.NativeRateSmoothStep_0_9_10_0_29_72"},
    {0x0229F2A4, "bla import.paintsplash.NativeRateSmoothStep_0_9_10_0_29_72"},
    {0x022A0150, "bla import.paintsplash.NativeRateSmoothStep_11_8_10_7_3_16"},
    {0x022A0194, "bla import.paintsplash.NativeRateSmoothStep_12_9_11_12_3_36"},
    {0x022A0274, "bla import.paintsplash.NativeRateSmoothStep_9_10_11_9_9_32"},
    {0x022A02D4, "bla import.paintsplash.NativeRateSmoothStep_13_12_7_13_11_36"},
    {0x02298B58, "bla import.paintsplash.NativeRateSmoothStep_30_0_9_1_29_84"},
    {0x022A013C, "bla import.paintsplash.NativeRateNear_10_0_8_3_16"},
    {0x022A0160, "bla import.paintsplash.NativeRateNear_10_0_9_3_36"},
    {0x022A0248, "bla import.paintsplash.NativeRateNear_12_0_8_9_32"},
    {0x022A02AC, "bla import.paintsplash.NativeRateNear_12_0_8_11_36"},
    {0x0229F098, "bla import.paintsplash.NativeRateRideNear"},
    {0x0229F0DC, "bla import.paintsplash.NativeRateRideNear"},
    {0x0217E76C, "bla import.paintsplash.NativeRateSlides_7_12_7_28_0"},
    {0x0217E774, "bla import.paintsplash.NativeRateSlides_13_8_9_28_4"},
    {0x0229D27C, "bla import.paintsplash.NativeRateTwist"},
    {0x022A1858, "bla import.paintsplash.NativeRateFromWallsBack"}, {0x022A1780, "bla import.paintsplash.NativeRateFromWallsAll"}, {0x022A17B4, "bla import.paintsplash.NativeRateFromWalls"},
    {0x022C4518, "bla import.paintsplash.NativeRateShoveKept"},
    {0x02295D4C, "bla import.paintsplash.NativeRateSideCameraComes"},
    {0x022DE1AC, "bla import.paintsplash.NativeRateFollows"},
    {0x02298A84, "bla import.paintsplash.NativeRateStateIs_12_7_29_88"}, {0x0229A708, "bla import.paintsplash.NativeRateStateIs_6_12_30_44"}, {0x0229A004, "bla import.paintsplash.NativeRateStateIs_0_7_31_4"},
    {0x02299014, "bla import.paintsplash.NativeRateState_12_29_8"}, {0x02299D00, "bla import.paintsplash.NativeRateState_9_29_120"}, {0x0229A314, "bla import.paintsplash.NativeRateState_8_30_4"}, {0x0229E2F0, "bla import.paintsplash.NativeRateState_0_31_16"},
    {0x02298B6C, "bla import.paintsplash.NativeRateIsThere_9_11"},
    {0x0229FAF4, "bla import.paintsplash.NativeRateLeftToZero_9_12_25"},
    {0x0232FD54, "bla import.paintsplash.NativeRateSlopePull"},
    {0x0232FD14, "bla import.paintsplash.NativeRateSlopeSpeed"}, {0x0232FDB8, "bla import.paintsplash.NativeRateSlopeWay"},
    {0x0232A5B4, "bla import.paintsplash.NativeRateStretchBegin"}, {0x0232A5D8, "bla import.paintsplash.NativeRateStretchNow"},
    {0x0232A6C0, "bla import.paintsplash.NativeRateStretchWay"}, {0x0232A740, "bla import.paintsplash.NativeRateStretch"},
    {0x026589DC, "bla import.paintsplash.NativeRateAdd_8_6_28"},
    {0x023DE284, "bla import.paintsplash.NativeRateSlowPaint_7"}, {0x023DE300, "bla import.paintsplash.NativeRateSlowPaint_13"},
    {0x023165CC, "bla import.paintsplash.NativeRateWholeStepHalf_29_12_0"},
    {0x02316744, "bla import.paintsplash.NativeRateDownTest_12_12"},
    {0x02126140, "bla import.paintsplash.NativeRateTilt"}, {0x021261C4, "bla import.paintsplash.NativeRateTiltDown"},
};

// Every place where a time that runs with the pictures decides that something is over, or a roll decides that something happens.
const Code kTimes[] = {
    {0x021A4C4C, "bla import.paintsplash.NativeRateUntil_29_1"}, {0x0231C1F8, "bla import.paintsplash.NativeRateAddLater_13_13_0"}, {0x0231C24C, "bla import.paintsplash.NativeRateUntil_13_0"},
    {0x022ACC08, "bla import.paintsplash.NativeRateUntil_30_31"},
    {0x023692C0, "bla import.paintsplash.NativeRateUntil_9_12"}, {0x023AC5F8, "bla import.paintsplash.NativeRateUntil_0_8"},
    {0x023AC67C, "bla import.paintsplash.NativeRateUntil_0_8"}, {0x023AC6D0, "bla import.paintsplash.NativeRateUntil_11_9"},
    {0x0231C714, "bla import.paintsplash.NativeRateReached_29_10"}, {0x0231C748, "bla import.paintsplash.NativeRateReached_12_0"},
    {0x02391C98, "bla import.paintsplash.NativeRateNotOver_0_12"}, {0x02600F68, "bla import.paintsplash.NativeRateNotOver_4_3"},
    {0x02601170, "bla import.paintsplash.NativeRateNotAbove_3_12"},
    {0x02299F14, "bla import.paintsplash.NativeRateNotOver_12_31"}, {0x02299F70, "bla import.paintsplash.NativeRateNotUnder_12_31"},
    {0x0232A330, "bla import.paintsplash.NativeRateUpToZero_12_12_13"}, {0x0232A34C, "bla import.paintsplash.NativeRateUpToZero_12_13_0"},
    {0x0232A4C8, "bla import.paintsplash.NativeRateUpToZero_11_12_13"}, {0x02451C00, "bla import.paintsplash.NativeRateUpToZero_11_12_31"},
    {0x021208C4, "bla import.paintsplash.NativeRateMsLeft_13_1_11_29_28_36"},
    {0x02120A60, "bla import.paintsplash.NativeRateMsLeft_13_1_12_29_28_36"},
    {0x02120B44, "bla import.paintsplash.NativeRateMsLeft_13_1_9_29_28_36"},
    {0x02120C7C, "bla import.paintsplash.NativeRateMsLeft_13_1_10_29_28_36"},
    {0x02120BCC, "bla import.paintsplash.NativeRateMsLeft_29_1_9_29_28_40"},
    {0x02120DA8, "bla import.paintsplash.NativeRateMsLeft_29_1_10_29_28_40"},
    {0x02152384, "bla import.paintsplash.NativeRateMsLeft_29_8_7_29_31_0"},
    {0x0217A1A4, "bla import.paintsplash.NativeRateMsLeft_6_1_11_28_31_524"},
    {0x0217A254, "bla import.paintsplash.NativeRateMsUp_3_1_7_28_4_31_552"},
    {0x026042C0, "bla import.paintsplash.NativeRateMsLeft_12_11_13_12_3_20"},
    {0x021296C8, "bla import.paintsplash.NativeRateFades_9_8_6_9"},
    {0x0222D4C4, "bla import.paintsplash.NativeRateLeft_0_0_13"},
    {0x0222DB64, "bla import.paintsplash.NativeRateLeft_11_0_11"},
    {0x022A4474, "bla import.paintsplash.NativeRateUntil_0_13"},
    {0x022A4490, "bla import.paintsplash.NativeRateUntil_13_0"},
    {0x0219BF64, "bla import.paintsplash.NativeRateUntil_9_10"},
    {0x0219DA3C, "bla import.paintsplash.NativeRateUntil_0_13"},
    {0x0217BC58, "bla import.paintsplash.NativeRateStaysAbove_29_30"},
    {0x0263B14C, "bla import.paintsplash.NativeRateBegan_8_28_30_604"},
    {0x0263B344, "bla import.paintsplash.NativeRateBegan_11_30_30_604"},
    {0x0263B360, "bla import.paintsplash.NativeRateBegan_11_30_30_604"},
    {0x026042A4, "bla import.paintsplash.NativeRateWasUnderZero"},
    {0x023DE1AC, "bla import.paintsplash.NativeRateLeft_9_9_28"}, {0x023DE41C, "bla import.paintsplash.NativeRateLeft_7_12_28"},
    {0x023DE360, "bla import.paintsplash.NativeRateWasZero"},
    {0x02148580, "bla import.paintsplash.NativeRateLeft_13_13_1"}, {0x0217A2D8, "bla import.paintsplash.NativeRateUntil_7_8"},
    {0x0217BBE4, "bla import.paintsplash.NativeRateLeft_7_7_30"}, {0x022358FC, "bla import.paintsplash.NativeRateLeft_0_0_12"},
    {0x022A6ABC, "bla import.paintsplash.NativeRateRoll_1_11"}, {0x022A6AE4, "bla import.paintsplash.NativeRateRoll_1_0"},
    {0x02258A38, "bla import.paintsplash.NativeRateUntil_0_13"}, {0x02298830, "bla import.paintsplash.NativeRateUntil_0_8"},
    {0x02298868, "bla import.paintsplash.NativeRateUntil_0_8"}, {0x02298908, "bla import.paintsplash.NativeRateUntil_0_13"},
    {0x02298CB0, "bla import.paintsplash.NativeRateUntilFrom_13_12_8_29_24"}, {0x02298D48, "bla import.paintsplash.NativeRateUntilFrom_13_10_8_29_24"},
    {0x02298DAC, "bla import.paintsplash.NativeRateUntilFrom_13_12_8_29_24"}, {0x02298E50, "bla import.paintsplash.NativeRateLeftFrom_10_10_0_29_64"},
    {0x022993CC, "bla import.paintsplash.NativeRateUntil_6_8"}, {0x02299530, "bla import.paintsplash.NativeRateUntil_6_8"},
    {0x02299A58, "bla import.paintsplash.NativeRateLeftFrom_9_9_0_29_64"}, {0x02299B74, "bla import.paintsplash.NativeRateUntilFrom_0_8_7_29_24"},
    {0x02299C0C, "bla import.paintsplash.NativeRateUntilFrom_0_10_7_29_24"}, {0x02299C70, "bla import.paintsplash.NativeRateUntilFrom_0_11_7_29_24"},
    {0x02299D28, "bla import.paintsplash.NativeRateUntil_10_0"}, {0x0229A0B8, "bla import.paintsplash.NativeRateUntil_11_12"},
    {0x0229A0EC, "bla import.paintsplash.NativeRateUntilFrom_11_12_31_31_12"}, {0x0229A538, "bla import.paintsplash.NativeRateUntil_10_11"},
    {0x0229A618, "bla import.paintsplash.NativeRateUntil_10_13"}, {0x0229A6BC, "bla import.paintsplash.NativeRateUntil_10_0"},
    {0x0229A730, "bla import.paintsplash.NativeRateUntil_12_0"}, {0x0229AAF0, "bla import.paintsplash.NativeRateLeftFrom_13_13_12_30_28"},
    {0x0229CC0C, "bla import.paintsplash.NativeRateLeft_11_11_31"}, {0x0229CD30, "bla import.paintsplash.NativeRateUntil_0_31"},
    {0x0229CE64, "bla import.paintsplash.NativeRateLeft_13_11_30"}, {0x0229CEC0, "bla import.paintsplash.NativeRateLeft_0_13_30"},
    {0x0229D360, "bla import.paintsplash.NativeRateLeft_13_13_31"}, {0x0229E0CC, "bla import.paintsplash.NativeRateLeftFrom_0_0_1_31_32"},
    {0x0229E188, "bla import.paintsplash.NativeRateLeftFrom_13_13_1_30_28"}, {0x0229E308, "bla import.paintsplash.NativeRateAddFrom_13_13_1_31_20"}, {0x0229E318, "bla import.paintsplash.NativeRateUntil_13_12"},
    {0x0229E3BC, "bla import.paintsplash.NativeRateLeft_0_0_1"}, {0x022A04E0, "bla import.paintsplash.NativeRateLeft_12_13_31"},
    {0x022A5448, "bla import.paintsplash.NativeRateAddUntil_9_9_30_8"}, {0x022A5504, "bla import.paintsplash.NativeRateLeftFrom_0_12_30_30_20"},
    {0x022A5468, "bla import.paintsplash.NativeRateTimeSet_11_30_20"}, {0x022A55BC, "bla import.paintsplash.NativeRateTimeSet_13_30_20"}, {0x02311A40, "bla import.paintsplash.NativeRateTimeSet_0_31_16"},
    {0x022A6524, "bla import.paintsplash.NativeRateUntil_12_13"}, {0x022A684C, "bla import.paintsplash.NativeRateUntil_12_13"},
    {0x022AA0B8, "bla import.paintsplash.NativeRateLeft_12_9_8"}, {0x022AA1DC, "bla import.paintsplash.NativeRateUntil_11_13"},
    {0x022F2EAC, "bla import.paintsplash.NativeRateLeft_13_13_12"}, {0x022F398C, "bla import.paintsplash.NativeRateUntil_0_12"},
    {0x022F4258, "bla import.paintsplash.NativeRateUntil_10_9"}, {0x022F4294, "bla import.paintsplash.NativeRateUntil_10_9"},
    {0x02307244, "bla import.paintsplash.NativeRateUntil_0_13"}, {0x0230903C, "bla import.paintsplash.NativeRatePast_13_31"},
    {0x0230937C, "bla import.paintsplash.NativeRatePast_13_0"}, {0x02309794, "bla import.paintsplash.NativeRateUntil_3_4"},
    {0x023098C4, "bla import.paintsplash.NativeRateUntil_0_13"}, {0x02309970, "bla import.paintsplash.NativeRateUntil_3_4"},
    {0x02309C3C, "bla import.paintsplash.NativeRateLeft_13_13_0"}, {0x0230A21C, "bla import.paintsplash.NativeRateUntil_12_13"},
    {0x0230A3E0, "bla import.paintsplash.NativeRateUntil_13_0"}, {0x0230A47C, "bla import.paintsplash.NativeRateUntil_13_0"},
    {0x0230A6E8, "bla import.paintsplash.NativeRateUntil_0_13"}, {0x0230BAC4, "bla import.paintsplash.NativeRateUntil_13_0"},
    {0x02310E10, "bla import.paintsplash.NativeRateUntil_0_13"}, {0x02311004, "bla import.paintsplash.NativeRateUntil_0_13"},
    {0x02311270, "bla import.paintsplash.NativeRateUntil_12_10"}, {0x0232B6EC, "bla import.paintsplash.NativeRateUntil_12_13"},
    {0x0232BC94, "bla import.paintsplash.NativeRateUntil_30_13"}, {0x0232CA24, "bla import.paintsplash.NativeRateAddLater_0_13_0"}, {0x0232CA64, "bla import.paintsplash.NativeRateUntil_13_0"},
    {0x0232CB28, "bla import.paintsplash.NativeRateUntil_0_13"},
};

const Code kSitesEur[] = {{0x0219BCB4, "bla import.paintsplash.NativeRateFall_6_12_13_0"}, {0x0219BF90, "bla import.paintsplash.NativeRateUntil_9_8"}};
const Code kLeaves[] = {
    {0x0225F9C4, "import.paintsplash.NativeRateKeepPlace"},
    {0x0225FB64, "import.paintsplash.NativeRateDown2_0_12"},
    {0x0229E494, "import.paintsplash.NativeRateAddFirst_8_8_12_3_36"},
    {0x0229E4AC, "import.paintsplash.NativeRateSubFirst_8_8_12_3_36"},
    {0x022C4230, "import.paintsplash.NativeRateDownTest_11_11"},
    {0x0231C510, "import.paintsplash.NativeRateDown_0_12"},
    {0x02311ABC, "import.paintsplash.NativeRateLeftFrom_12_12_13_3_16"},
    {0x02311D08, "import.paintsplash.NativeRateLeft_12_12_13"},
    {0x02295B14, "import.paintsplash.NativeRateUntil_0_13"},
    {0x0235851C, "import.paintsplash.NativeRateIsOver"},
    {0x02358530, "import.paintsplash.NativeRateLooped"},
    {0x0243BD34, "import.paintsplash.NativeRatePressed"},
    {0x0243BD50, "import.paintsplash.NativeRateReleased"},
};

// Places that go on somewhere else when the hook says so.
struct Other {
    uint32_t usa;
    const char* instruction;
    const char* text;
    uint32_t to;
};
const Other kOthers[] = {
    {0x022985AC, "lwz r0,4(r29)", "import.paintsplash.NativeRateRests_29_4", 0x02298A70},
    {0x0229E164, "lwz r7,16(r30)", "import.paintsplash.NativeRateRests_30_16", 0x0229E2C4},
    {0x02298ECC, "cmplw r5,r9", "import.paintsplash.NativeRateStillRuns_5_29_64", 0x02298E30},
    {0x02299AD4, "cmplw r6,r0", "import.paintsplash.NativeRateStillRuns_6_29_64", 0x02299A38},
    {0x0229AB6C, "cmplw r9,r6", "import.paintsplash.NativeRateStillRuns_9_30_28", 0x0229AAD0},
    {0x02133418, "fcmpu cr0,f1,f30", "import.paintsplash.NativeRateBattleFall", 0x02133460},
    {0x02133DDC, "fcmpu cr0,f1,f13", "import.paintsplash.NativeRateBattleJump", 0x02133E6C},
    {0x0229FAEC, "fcmpu cr0,f12,f31", "import.paintsplash.NativeRateBaitWaits", 0x0229FB64},
};

struct Instead {
    uint32_t usa;
    const char* first;
    const char* text;
};
const Instead kInstead[] = {  // whole functions that we do ourselves at Native 60 and above
    {0x0224FCB4, "mflr r0", "import.paintsplash.NativeRateJump"},
    {0x022C45A0, "mflr r0", "import.paintsplash.NativeRateItemMoves"},
    {0x022ADD0C, "stwu r1, -0x18(r1)", "import.paintsplash.NativeRateWindRot"},
};

// Parts of functions that run once for every whole step, from the state at its beginning. Every picture of the step runs it again, with what is true then, and shows the share of the way that belongs to it.
struct Section {
    uint32_t from;
    const char* first;
    uint32_t to;
    const char* then;
    const char* name;
    uint32_t shows = 0;  // where the function puts what it shows into the scene, when it does that inside the section
};
const Section kSections[] = {
    {0x0217C4B0, "lwz r3,20(r30)", 0x0217C694, "lfs f10,724(r31)", "Panel"},
    {0x022952B4, "lbz r8,2(r30)", 0x022954F0, "addi r5,r1,20", "SideCamera"},
    {0x0229FB64, "lwz r8,72(r31)", 0x022A0054, "lmw r27,20(r1)", "Bait"},
    {0x0231D528, "mr r3,r30", 0x0231D8D4, "lwz r28,112(r1)", "Camera"},
    {0x023AC4E0, "lfs f8,384(r30)", 0x023AC584, "lbz r6,306(r30)", "Fills"},
    {0x02403834, "li r23,0", 0x02403980, "lmw r23,60(r1)", "InkDrop"},
    {0x021297AC, "lwz r3,20(r30)", 0x0212A028, "lmw r24,144(r1)", "BattleCamera", 0x02129E5C},
};

struct Rounds {
    uint32_t usa;
    const char* first;
    int skipped;
};
const Rounds kRounds[] = {
    {0x02128548, "stwu r1,-96(r1)", 0},  // trembling in the battle: a new place by chance every time
    {0x021288AC, "stwu r1,-96(r1)", 0},
    {0x02170C84, "stwu r1,-72(r1)", 0},
    {0x021714AC, "stwu r1,-112(r1)", 0},
    {0x02175E50, "stwu r1,-408(r1)", 0},
    {0x0217D604, "stwu r1,-200(r1)", 0},
    {0x0219001C, "stwu r1,-424(r1)", 1},
    {0x021A2D5C, "stwu r1,-288(r1)", 0},
    {0x022E21E4, "stwu r1,-48(r1)", 0},  // an enemy that stands waits for Mario
    {0x022E2748, "mflr r0", 0},
    {0x0230F158, "mflr r0", 0},
    {0x02314CAC, "mflr r0", 0},
    {0x02314F18, "stwu r1,-344(r1)", 0},
    {0x0231BEB8, "mflr r0", 0},
    {0x0231D234, "mflr r0", 0},
    {0x0232EB40, "stwu r1,-208(r1)", 0},
    {0x02331394, "stwu r1,-104(r1)", 0},
    {0x02332674, "stwu r1,-576(r1)", 0},
    {0x02333884, "mflr r0", 0},
    {0x02336570, "mflr r0", 0},
    {0x0260C7E4, "stwu r1,-112(r1)", 1},
    {0x02611A34, "stwu r1,-176(r1)", 1},
};

// What counts its steps down one whole tick at a time runs once for every whole step. The places of the things it moves are shown on their way.
struct Mover {
    uint32_t usa;
    const char* first;
    int things, size;
};
const Mover kMovers[] = {
    {0x02147864, "mflr r0", 64, 112},  // coins and the other things that jump out of something
    {0x0214C9C8, "mflr r0", 32, 120},
    {0x0214D658, "mflr r0", 32, 112},
    {0x02151D30, "mflr r0", 99, 104},
    {0x0259EC10, "mflr r0", 0, 0},  // sounds that fade
};
}

std::string patch() {
    char line[96];
    std::string out = R"ASM([NativeRateCode]
moduleMatches = 0x7467d6cf, 0xca6b9a52
.origin = codecave
_NativeRateFirstBody:
mflr r0
b BODY1
_NativeRateFirst:
stwu r1, -0x18(r1)
mflr r0
stw r0, 0x1C(r1)
stw r3, 8(r1)
bl import.paintsplash.NativeRateScriptsBegin
cmpwi r3, 0
beq _NativeRateFirstDone
lwz r3, 8(r1)
bl _NativeRateFirstBody
bl import.paintsplash.NativeRateScriptsEnd
_NativeRateFirstDone:
lwz r0, 0x1C(r1)
mtlr r0
addi r1, r1, 0x18
blr
_NativeRateLastBody:
stwu r1, -0x20(r1)
b BODY2
_NativeRateLast:
stwu r1, -0x18(r1)
mflr r0
stw r0, 0x1C(r1)
stw r3, 8(r1)
bl import.paintsplash.NativeRateLastBegin
cmpwi r3, 0
beq _NativeRateLastDone
lwz r3, 8(r1)
bl _NativeRateLastBody
bl import.paintsplash.NativeRateScriptsEnd
_NativeRateLastDone:
lwz r0, 0x1C(r1)
mtlr r0
addi r1, r1, 0x18
blr
_NativeRateScriptStep:
stwu r1, -0x10(r1)
mflr r0
stw r0, 0x14(r1)
bl import.paintsplash.NativeRateScriptStep
lwz r0, 0x14(r1)
mtlr r0
addi r1, r1, 0x10
blr
)ASM";
    for (const auto& [name, usa] : {std::pair{"BODY1", 0x0211A5F4u}, {"BODY2", 0x0211A720u}}) {
        snprintf(line, sizeof line, "0x%08X", release::code(usa));
        out.replace(out.find(name), 5, line);
    }
    int n = 0;
    for (const Rounds& s : kRounds) {
        char part[640];
        snprintf(part, sizeof part, R"ASM(.origin = codecave
_NativeRateBody%d:
%s
b 0x%08X
_NativeRateRounds%d:
stwu r1, -0x28(r1)
mflr r0
stw r0, 0x2C(r1)
stw r3, 8(r1)
stw r4, 0xC(r1)
stw r5, 0x10(r1)
stw r6, 0x14(r1)
stfs f1, 0x18(r1)
bl import.paintsplash.NativeRateRoundBegin
cmpwi r3, 0
li r3, %d
beq _NativeRateSkip%d
lwz r3, 8(r1)
lwz r4, 0xC(r1)
lwz r5, 0x10(r1)
lwz r6, 0x14(r1)
lfs f1, 0x18(r1)
bl _NativeRateBody%d
stw r3, 8(r1)
bl import.paintsplash.NativeRateScriptsEnd
lwz r3, 8(r1)
_NativeRateSkip%d:
lwz r0, 0x2C(r1)
mtlr r0
addi r1, r1, 0x28
blr
0x%08X = b _NativeRateRounds%d
)ASM", n, s.first, release::code(s.usa + 4), n, s.skipped, n, n, n, release::code(s.usa), n);
        out += part;
        n++;
    }
    for (const Mover& s : kMovers) {
        char part[768];
        snprintf(part, sizeof part, R"ASM(.origin = codecave
_NativeRateMoverBody%d:
%s
b 0x%08X
_NativeRateMover%d:
stwu r1, -0x18(r1)
mflr r0
stw r0, 0x1C(r1)
stw r3, 8(r1)
li r4, %d
li r5, %d
bl import.paintsplash.NativeRateMoverBegin
cmpwi r3, 0
beq _NativeRateMoverShows%d
_NativeRateMoverRound%d:
lwz r3, 8(r1)
bl _NativeRateMoverBody%d
lwz r3, 8(r1)
li r4, %d
li r5, %d
bl import.paintsplash.NativeRateMoverEnd
cmpwi r3, 0
bne _NativeRateMoverRound%d
_NativeRateMoverShows%d:
lwz r3, 8(r1)
li r4, %d
li r5, %d
bl import.paintsplash.NativeRateMoverShows
lwz r0, 0x1C(r1)
mtlr r0
addi r1, r1, 0x18
blr
0x%08X = b _NativeRateMover%d
)ASM", n, s.first, release::code(s.usa + 4), n, s.things, s.size, n, n, n, s.things, s.size, n, n, s.things, s.size, release::code(s.usa), n);
        out += part;
        n++;
    }
    for (const Code& s : kLeaves) {
        char part[320];
        const bool r0 = strstr(s.text, "_0_");
        snprintf(part, sizeof part, R"ASM(.origin = codecave
_NativeRateLeaf%d:
stwu r1, -0x10(r1)
stw r0, 8(r1)
mflr r0
stw r0, 0x14(r1)
bl %s
%slwz r0, 0x14(r1)
mtlr r0
lwz r0, 8(r1)
addi r1, r1, 0x10
b 0x%08X
0x%08X = b _NativeRateLeaf%d
)ASM", n, s.text, r0 ? "stw r0, 8(r1)\n" : "", release::code(s.usa + 4), release::code(s.usa), n);
        out += part;
        n++;
    }
    for (const Section& s : kSections) {
        char part[640], shows[96] = "";
        if (s.shows) snprintf(shows, sizeof shows, "bge _NativeRateSectionOver%d\nb 0x%08X\n_NativeRateSectionOver%d:\n", n, release::code(s.shows), n);
        snprintf(part, sizeof part, R"ASM(.origin = codecave
_NativeRateSection%d:
bl import.paintsplash.NativeRate%sBegin
%s
b 0x%08X
_NativeRateSectionEnd%d:
bl import.paintsplash.NativeRate%sEnd
bgt _NativeRateSection%d
%s%s
b 0x%08X
0x%08X = b _NativeRateSection%d
0x%08X = b _NativeRateSectionEnd%d
)ASM", n, s.name, s.first, release::code(s.from + 4), n, s.name, n, shows, s.then, release::code(s.to + 4), release::code(s.from), n, release::code(s.to), n);
        out += part;
        n++;
    }
    for (const Other& s : kOthers) {
        char part[320];
        snprintf(part, sizeof part, R"ASM(.origin = codecave
_NativeRateOther%d:
bl %s
beq _NativeRateSame%d
b 0x%08X
_NativeRateSame%d:
%s
b 0x%08X
0x%08X = b _NativeRateOther%d
)ASM", n, s.text, n, release::code(s.to), n, s.instruction, release::code(s.usa + 4), release::code(s.usa), n);
        out += part;
        n++;
    }
    for (const Instead& s : kInstead) {
        char part[320];
        snprintf(part, sizeof part, R"ASM(.origin = codecave
_NativeRateInstead%d:
stwu r1, -0x10(r1)
mflr r0
stw r0, 0x14(r1)
bl %s
lwz r0, 0x14(r1)
mtlr r0
addi r1, r1, 0x10
beqlr
%s
b 0x%08X
0x%08X = b _NativeRateInstead%d
)ASM", n, s.text, s.first, release::code(s.usa + 4), release::code(s.usa), n);
        out += part;
        n++;
    }
    auto put = [&](const Code& s) {
        const uint32_t at = release::code(s.usa);
        if (!at) return;
        snprintf(line, sizeof line, "0x%08X = %s\n", at, s.text);
        out += line;
    };
    for (const Code& s : kSites) put(s);
    for (const Code& s : kTimes) put(s);
    if (const uint32_t from = release::code(0x025E306C), to = release::code(0x025E3104); from && to) {
        snprintf(line, sizeof line, "0x%08X = b 0x%08X\n", from, to);
        out += line;
    }
    if (release::id() == release::Id::CS_EUR)
        for (const Code& s : kSitesEur) {
            snprintf(line, sizeof line, "0x%08X = %s\n", s.usa, s.text);
            out += line;
        }
    return out;
}

namespace {
const release::Data kTimer{0x100B5F30}, kPad{0x100B5EDC}, kRoom{0x100B5EF8}, kBattle{0x100B5F40}, kBattleUi{0x100B5F44};
constexpr uint32_t kTurnBattle = 12, kTurnStep = 16, kTurnChooses = 3, kTurnAt = 20, kTurnLooks = 20, kChosenCard = 1728, kCardWindow = 28, kCardBack = 0x2C4A, kFlees = 0x2C4B;
constexpr uint32_t kRoomState = 8, kRoomFills = 1, kRoomWaits = 2;
constexpr uint32_t kSteps[] = {40, 52, 88, 136, 184};
constexpr size_t kBase = 2, kField = 3;
constexpr uint32_t kFieldSpeed = 132;
constexpr uint32_t kLimit = 216;
constexpr int kLater = 10;
constexpr uint32_t kPressed = 28, kReleased = 32;
constexpr uint32_t kTouches = 280;
constexpr uint32_t kOver = 85, kLooped = 86, kJustBegun = 192;
constexpr uint8_t kLoopedBefore = 2, kLoopsSoon = 3, kOverSoon = 0x80;

constexpr int kMostPictures = 8;
bool g_on = false, g_inside = false;
int g_split = 2;  // pictures of a whole step
// In what a whole step is counted: its pictures, or 2048 at Native 90 and 180. A third is no exact number: many times would end one step late. Uneven parts of 2048 always add up to the whole step.
int g_parts = 2, g_done = 0, g_nested = 0;
constexpr int kFine = 2048;
int parts_at(int picture) { return g_parts == g_split ? picture : (picture * g_parts + g_split / 2) / g_split; }
uint32_t g_ticks = 0;
int g_shown = 0;  // pictures of the whole step that is open
int g_step = 1, g_step_before = 1, g_rounds = 0, g_wholes = 0, g_taken = kStepParts;  // g_rounds: whole steps that begin in this picture, g_wholes: that end in it
bool g_handed = false;  // g_taken went to the display
bool g_mid = false, g_open = false, g_last = false;       // the picture begins, ends in the middle of a whole step
uint32_t g_picture = 0, g_began = 0;  // g_began: the picture with the first part of the whole step that is open at the start of this one
uint32_t g_pressed = 0, g_released = 0, g_pad_picture = 0;
struct Buttons {
    uint32_t pressed = 0, released = 0;
} g_first, g_first_before;  // what the first scripts of this and of the last whole step saw
double g_factor = 1;
float g_kept[std::size(kSteps)], g_seen[std::size(kSteps)];
bool g_speed_set = false, g_speed_lent = false, g_speed_mixed = false;
int g_speed_left = 0;
float g_speed_before = 1, g_speed = 1;

// At Native 60 and above a whole step of the 30 fps simulation is g_parts sub-ticks, and most pictures are one g_split-th of them.
// Intermediate sub-steps show the partial motion; end-of-step decisions wait until the whole step completes (g_wholes > 0), and scripts run on whole steps only.
bool half_step() { return g_on && !g_wholes; }
bool whole() { return g_inside || !half_step(); }

float each() { return !g_on || g_inside ? 1.0f : (float)g_step / g_parts; }
bool short_steps() { return g_on && g_parts > 2; }  // of less than a tick
uint32_t countUp(Cpu*, uint32_t v) { return v + (each() == 1.0f || g_rounds ? 1 : 0); }
uint32_t countDown(Cpu*, uint32_t v) { return v - (each() == 1.0f || g_rounds ? 1 : 0); }
uint32_t countDownTest(Cpu* c, uint32_t v) {
    v = countDown(c, v);
    cr0_rc(c, v);
    return v;
}
uint32_t countDownCarryTest(Cpu* c, uint32_t v) {
    if (v == 0) {
        c->xer_ca = 0;
        v = 0xFFFFFFFFu;
    } else {
        c->xer_ca = 1;
        if (each() == 1.0f || g_rounds) v -= 1;
    }
    cr0_rc(c, v);
    return v;
}
double part(double share) {
    const float n = each();
    if (n == 1.0f) return share;
    if (n == 0.5f && share <= 1.0) return 1.0 - std::sqrt(1.0 - share);
    return 1 - std::pow(1 - share, n);
}
// How many times as long as this picture so many sub-ticks are.
double times(double ticks) { return g_parts == g_split ? (float)ticks / g_step : ticks / g_step; }
double factor() { return times(g_parts * std::max(g_rounds, 1)); }

// What a whole step changes before it moves something (a speed that is damped, a direction that turns) changes all at once in the first sub-step: all sub-steps then move with the same value, as the
// whole step does. What was not there yet at the start of the whole step gets its missed sub-ticks as well.
std::mutex g_lock;
constexpr size_t kMostKept = 512;
template <class T> using Kept = std::unordered_map<uint32_t, T>;
struct Visit {
    uint32_t picture = 0;
    int missed_ticks = 0;
    bool set = false, waits = false;
};
struct Value {
    uint32_t picture = 0;
    double before = 0, now = 0;
};
struct Way {
    uint32_t picture = 0;
    double x = 0, y = 0, z = 0;
};
struct Smooth {
    uint32_t picture = 0;
    double from = 0, left = 0, to = 0;
};
struct Half {
    uint32_t picture = 0, state = 0;
    double per_tick = 0;
};
Kept<Half> g_halves;
Kept<Visit> g_visits;
Kept<Value> g_values;
Kept<Way> g_ways;
Kept<Smooth> g_smooths;

bool splits() { return g_on && !g_inside; }
bool kept_from_half(uint32_t picture) { return splits() && g_mid && picture + 1 == g_picture; }
Visit visit(uint32_t at) {
    if (!splits()) return {};
    std::lock_guard lock(g_lock);
    Visit& v = g_visits[at];
    if (v.picture != g_picture) {
        const bool kept = kept_from_half(v.picture);
        v = {g_picture, g_mid && !kept ? g_done : 0, false, (v.set || v.waits) && kept};
    }
    return v;
}
bool starts_late(uint32_t at) { return visit(at).missed_ticks != 0; }
int turns(uint32_t at) { return splits() ? starts_late(at) + g_rounds : 1; }
double units(uint32_t at) { return each() + (double)visit(at).missed_ticks / g_parts; }

// A late picture that ends one whole step and begins the next moves the remaining sub-ticks of the open whole step with the value of the picture before.
double over_picture(uint32_t at, double now) {
    if (!splits()) return now;
    std::lock_guard lock(g_lock);
    Value& v = g_values[at];
    if (v.picture != g_picture) v = {g_picture, kept_from_half(v.picture) ? v.now : now, now};
    v.now = now;
    const int rem = std::min(g_step, g_parts - g_done);
    return g_mid && g_step > rem ? (v.before * rem + now * (g_step - rem)) / g_step : now;
}
// What changes its speed and moves in one go does its whole step at once in the first sub-step and shows each sub-step's share of the way; later sub-steps bring the rest. When something else changed
// the state in between, the rest is no longer true and a new whole step begins.
template <class Whole, class State> double in_halves(uint32_t at, Whole whole, State state) {
    std::lock_guard lock(g_lock);
    Half& h = g_halves[at];
    double way = 0;
    int left = g_step;
    if (g_mid) {
        const int take = std::min(left, g_parts - g_done);
        const bool kept = kept_from_half(h.picture) && h.state == state();
        const double per_tick = kept ? h.per_tick : whole() / (g_parts - g_done);
        way += per_tick * take;
        left -= take;
        if (g_done + take < g_parts) h = {g_picture, state(), per_tick};
    }
    while (left > 0) {
        const int take = std::min(left, g_parts);
        const double all = whole();
        way += take == g_parts ? all : all * take / g_parts;
        if (take < g_parts) h = {g_picture, state(), all / g_parts};
        left -= take;
    }
    return way;
}
void forget();
}

int take_step() {
    g_handed = true;
    return std::exchange(g_taken, kStepParts / parts());
}
float share() { return g_step / (g_on ? (float)g_parts : 2.0f); }

namespace {
float g_owed = 0, g_passed = 0;
bool g_behind = false, g_late = false;
float g_real = 0;    // battle speed: pictures of real time since the last shown one, with what rounding left over
int g_counted = 0;   // of them handed to the display

// The pictures of real time that have passed for the display. An undrawn step delays the next one a little: only from three quarters on that is another picture.
int real_pictures(float ticks, int least, int limit) {
    if (std::exchange(g_handed, false)) g_real = std::clamp(g_real - g_counted, -1.0f, 1.0f);
    g_real += ticks;
    return g_counted = std::clamp((int)std::floor(g_real + 0.25f), least, limit);
}

// Battle speed: the time since the last shown picture, TIMES as long. It is taken in steps that end with a whole step at the latest, and only the last one is shown.
// A device that is late for its pictures takes whole steps only: a round costs the same time for a short step.
int hurried_step(float ticks, int times, int whole, int done) {
    g_passed += ticks * times;
    if (!g_behind) {
        g_late = g_on && g_passed > 1.5f * times;
        g_owed = std::min(g_owed + std::exchange(g_passed, 0.0f), (float)(times * whole));
    }
    const int step = g_on ? std::clamp((int)std::lround(g_owed), 1, whole - done) : whole;
    g_owed -= step;
    g_behind = g_owed >= (!g_on ? 0.5f * whole : g_late ? whole - 0.5f : 0.5f);
    return step;
}
}

bool behind() { return g_behind; }

int whole_steps(float ticks, int limit, int align_parts = 1, int done = 0, bool reset = false) {
    static float rest = 0;
    static int last_align = 1;
    if (align_parts % 3 == 0) ticks = std::round(ticks * 1024) / 1024;  // a third is no exact float
    if (reset || align_parts != last_align) rest = 0;
    last_align = align_parts;
    const int later = (align_parts > 1 ? kLater * align_parts / 2 : kLater);
    constexpr float kSteady = 0.15f, kForget = 0.98f;
    int step = std::max((int)std::lround(ticks), 1);
    if (step > limit + later) {
        rest = 0;
        return align_parts > 1 && done ? align_parts - done : step;
    }
    if (align_parts <= 1) {
        if (step > limit) {
            rest = 0;
            return step;
        }
        const float off = ticks - step;
        if (std::fabs(off) < kSteady) rest *= kForget;
        if (std::fabs(off) >= kSteady) step = std::max((int)std::floor(ticks + rest + 0.5f), 1);
        else if (rest + off >= 1) step++;
        else if (rest + off <= -1 && step > 1) step--;
        rest = std::clamp(rest + ticks - step, -1.0f, 1.0f);
        return step;
    }
    if (step > limit) {
        rest = 0;
        step = std::clamp(step, 1, limit);
        if (done + step > align_parts && (done + step) % align_parts != 0) step -= (done + step) % align_parts;
        return step;
    }
    const int s0 = step;
    const float off = ticks - s0;
    if (std::fabs(off) < kSteady) {
        // Preserve whole-tick debt while decaying fractional rate mismatch (e.g. 60.00/120.00/240.00 Hz vs 59.94/119.88/239.76 Hz).
        const float debt = std::fabs(rest) < 0.5f ? 0.0f : std::clamp(std::round(rest), -(float)(align_parts / 2), (float)(align_parts / 2));
        rest = debt + (rest - debt) * kForget;
    }
    if (std::fabs(off) >= kSteady) {
        step = std::max((int)std::floor(ticks + rest + 0.5f), 1);
        if (step == 1 && s0 == 2 && !done && ticks + rest >= 0.75f) step = 2;
    } else if (rest + off >= 1.0f && (step > 1 || done + step + 1 <= align_parts)) {
        step++;
    } else if (rest + off <= -1.0f && step > 1 && (align_parts == 2 ? (step > 2 || done != 0) : (done + step - 1 <= align_parts || step > align_parts))) {
        step--;
    }
    step = std::clamp(step, 1, limit);
    if (done + step > align_parts && (done + step) % align_parts != 0) {
        const int down = step - ((done + step) % align_parts), up = down + align_parts;
        const float mid_step = down + 0.5f * align_parts;
        if (up <= limit && (std::fabs(off) < kSteady ? rest + (step - mid_step) >= (align_parts % 2 ? 0.0f : -0.5f) : rest + ticks - mid_step >= 0.0f)) step = up;  // a tie goes up, of three there is none
        else step = down;
    }
    rest = std::clamp(rest + ticks - step, -(float)align_parts, (float)align_parts);
    return step;
}

// A script that slows the field down often starts something in the same round, as the camera move that ends Mario's fall below the ring in Kiwano Temple. With 30 pictures the first step of it is
// still a full whole step at the old speed, so the remaining sub-steps of that whole step keep the old speed.
HLE(paintsplash, NativeRateFieldSpeed) {
    const uint32_t at = c->r[12] + kFieldSpeed;
    if (half_step() && g_inside && !g_speed_set && !g_speed_left) {
        g_speed_set = true;
        g_speed_before = ldf32(at);
    }
    stf32(at, (float)c->f[31].ps0);
}

namespace {
void lend_speed(uint32_t timer) {
    if (std::exchange(g_speed_set, false)) g_speed_left = g_mid ? g_parts - g_done : 0;
    if (!g_mid) g_speed_left = 0;
    const int use = std::min(g_speed_left, g_step);
    g_speed_left = std::max(0, g_speed_left - use);
    g_speed_lent = use > 0;
    g_speed_mixed = g_speed_lent && g_step > use;
    if (!g_speed_lent) return;
    g_speed = ldf32(timer + kFieldSpeed);
    stf32(timer + kFieldSpeed, g_speed + (g_speed_before - g_speed) * use / g_step);
}
}

HLE(paintsplash, NativeRateStepDone) {
    if (std::exchange(g_speed_lent, false)) stf32(c->r[29] + kFieldSpeed, g_speed);
    c->r[29] = ld32(c->r[1] + 20);
}

namespace {
void keep_mario();
void put_items_back();
}

HLE(paintsplash, NativeRateStep) {
    static unsigned loaded = 0;
    const bool loaded_changed = std::exchange(loaded, ss::load_count()) != ss::load_count();
    const bool next_on = on();
    const int next_split = std::max(parts(), 2);
    const bool mode_changed = next_on != g_on || (next_on && next_split != g_split);
    const bool reset = loaded_changed || mode_changed;
    constexpr uint32_t kPast = 2 * kMostPictures;
    if (loaded_changed) g_picture += kPast;  // nothing kept from before belongs to a loaded state or another step rate
    put_items_back();
    if (mode_changed) g_picture += kPast;
    if (reset) {
        g_ticks = 0;
        g_shown = 0;
        g_speed_set = false;
        g_speed_left = 0;
        g_pressed = g_released = 0;
    }
    g_on = next_on;
    g_split = next_split;
    g_parts = g_split & (g_split - 1) ? kFine : g_split;
    // up to g_step everything here counts pictures of this rate
    const int done = g_on ? g_shown : 0;
    const int whole = g_on ? g_split : 2;
    const int limit = (int)ld32(c->r[29] + kLimit) * whole / 2, later = kLater * whole / 2;
    const int align = g_on ? g_split : 1;
    const int times = fast_scene::races() ? 1 : fast_scene::g_unshown + 1;
    const bool fast = fast_scene::on();
    const float ticks = ((float)c->f[12].ps0 - 0.1f) * (whole * 0.5f);
    if (fast && reset) whole_steps(1.0f, limit, align, done, true);
    if (reset || times == 1) {
        g_owed = g_passed = 0;
        g_behind = g_late = false;
        g_real = g_counted = 0;
    }
    const float passed = ticks > limit + later ? (float)whole : ticks;
    // nothing is drawn while the button is held, so small steps would only cost time
    const int step = !fast ? whole_steps(ticks, limit, align, done, reset) : times == 1 ? whole - done : hurried_step(passed, times, whole, done);
    g_step_before = g_step;
    const int pictures = step > limit + later ? whole : std::clamp(step, 1, limit);
    // at Native 30 a hurried picture is never shorter than a whole step; counting shorter ones would make even pictures uneven
    g_taken = (fast && times > 1 ? real_pictures(passed, g_on ? 1 : std::min(whole, limit), limit) : pictures) * kStepParts / whole;
    g_step = g_on ? parts_at(done + pictures) - parts_at(done) : pictures;
    if (g_on) {
        g_done = parts_at(done);
        g_shown = (done + pictures) % g_split;
        g_mid = g_done != 0;
        g_open = g_shown != 0;
        g_rounds = (done + pictures + g_split - 1) / g_split - (done + g_split - 1) / g_split;
        g_wholes = (done + pictures) / g_split;
    } else {
        g_done = 0;
        g_mid = g_open = false;
        g_rounds = g_wholes = 1;
    }
    if (!g_mid) forget();
    g_ticks += g_step;
    g_picture++;
    if (!g_mid) g_began = g_picture;
    keep_mario();
    lend_speed(c->r[29]);
    c->f[12].ps0 = c->f[12].ps1 = g_on ? (float)g_step * (2.0f / g_parts) : (float)g_step;
}

namespace {
uint32_t before(uint32_t buttons) { return g_rounds && g_pad_picture + 1 == g_picture ? buttons : 0; }
void lend_steps(double k) {
    const uint32_t timer = ld32(kTimer);
    g_factor = k;
    for (size_t i = 0; i < std::size(kSteps); i++) {
        g_kept[i] = ldf32(timer + kSteps[i]);
        g_seen[i] = (float)((i == kField && g_speed_mixed ? g_kept[kBase] * g_speed : g_kept[i]) * k);
        stf32(timer + kSteps[i], g_seen[i]);
    }
    g_inside = true;
}
void take_steps_back() {
    g_inside = g_last = false;
    const uint32_t timer = ld32(kTimer);
    const double k = g_factor;
    for (size_t i = 0; i < std::size(kSteps); i++) {
        const float now = ldf32(timer + kSteps[i]);
        stf32(timer + kSteps[i], now == g_seen[i] ? g_kept[i] : (float)(now / k));
    }
}
void begin(Cpu* c, bool run) {
    if (!g_on) return ret(c, 1);
    if (g_inside) {
        g_nested++;
        return ret(c, 1);
    }
    if (!run) {
        const uint32_t pad = ld32(kPad);
        if (g_pad_picture + 1 != g_picture && g_pad_picture != g_picture) g_pressed = g_released = 0;
        g_pressed |= ld32(pad + kPressed);
        g_released |= ld32(pad + kReleased);
        g_pad_picture = g_picture;
        return ret(c, 0);
    }
    lend_steps(factor());
    ret(c, 1);
}

bool room_fills() {
    const uint32_t room = ld32(kRoom), state = room ? ld32(room + kRoomState) : 0;
    return state == kRoomFills || state == kRoomWaits;
}

bool starting(uint32_t function, uint32_t object) {
    constexpr size_t kMost = 256;
    static std::unordered_map<uint64_t, uint32_t> seen;
    if (seen.size() > kMost) std::erase_if(seen, [](const auto& s) { return s.second + 1 < g_picture; });
    const auto [at, added] = seen.try_emplace((uint64_t)function << 32 | object, g_picture);
    const bool before = !added && g_picture - at->second <= 1;
    at->second = g_picture;
    return !before;
}

// The card window takes these back after two steps of its own: the turn has to look at once, or the menu stays locked.
bool card_waits(uint32_t turn) {
    if (turn < mem::kMem2Start || turn >= mem::kMem2End || ld32(turn + kTurnBattle) != ld32(kBattle) || ld32(turn + kTurnStep) != kTurnChooses) return false;
    const uint32_t ui = ld32(kBattleUi), window = ui ? ld32(ui + kCardWindow) : 0;
    return ui && ((int32_t)ld32(ui + kChosenCard) >= 0 || (window && ld32(turn + kTurnAt) == kTurnLooks && (ld8(window + kCardBack) || ld8(window + kFlees))));
}
}

HLE(paintsplash, NativeRateScriptsBegin) {
    if (!g_inside && room_fills()) return ret(c, 1);
    if (g_on && !g_inside && g_rounds) {
        const uint32_t pad = ld32(kPad);
        g_first_before = g_first;
        g_first = {ld32(pad + kPressed) | before(g_pressed), ld32(pad + kReleased) | before(g_released)};
    }
    begin(c, g_rounds);
}

namespace {
constexpr release::Code kObjectOf{0x0226DBCC}, kMoveAlong{0x02262DF8};
std::vector<std::array<uint32_t, 4>> g_held;  // what the last scripts set to the hand that holds it: the fishing rod
}

HLE(paintsplash, NativeRateHeldMoves) {
    if (g_last) g_held.push_back({ld32(c->r[1] + 8), ld32(c->r[1] + 12), ld32(c->r[1] + 16), ld32(c->r[1] + 20)});
    guest_call(c, kMoveAlong, {c->r[3]});
}

// The scripts that run after the field and the battle see them after a whole step, and the buttons of the scripts before.
// In a picture without them the things they set to a hand still follow the hand.
HLE(paintsplash, NativeRateLastBegin) {
    if (g_inside) return begin(c, true);
    if (!g_on || room_fills()) return ret(c, 1);
    if (!g_wholes) {
        const uint32_t stack = c->r[1], handle = stack - 0x18;
        for (const auto& held : g_held) {
            c->r[1] = stack - 0x20;
            for (int i = 0; i < 4; i++) st32(handle + 4 * i, held[i]);
            if (const uint32_t object = guest_call(c, kObjectOf, {handle})) guest_call(c, kMoveAlong, {object});
        }
        c->r[1] = stack;
        return ret(c, 0);
    }
    g_held.clear();
    lend_steps(times(g_parts * g_wholes));
    g_last = true;
    ret(c, 1);
}

namespace {
bool g_still = false;  // inside a whole step that has trembled already
}
HLE(paintsplash, NativeRateRoundBegin) {
    if (g_inside && g_still) return ret(c, 0);
    const bool first = g_on && starting(c->lr, arg(c, 0));
    begin(c, g_rounds || first || card_waits(arg(c, 0)));
}

HLE(paintsplash, NativeRateScriptsEnd) {
    if (!g_inside) return;
    if (g_nested) {
        g_nested--;
        return;
    }
    take_steps_back();
}

namespace {
constexpr release::Code kModelOf{0x02414A40}, kDrawnOf{0x02135090};
constexpr uint32_t kThings = 752, kThingState = 0, kThingModel = 8, kThingDoes = 24, kThingPlace = 28, kPlaceInDrawn = 72;
struct Thing {
    uint32_t picture = 0, model = 0, does = 0;
    double from[3];
};
std::unordered_map<uint32_t, Thing> g_things;
int g_mover_rounds = 0;
void mover_round(uint32_t mover, uint32_t things, uint32_t size) {
    for (uint32_t i = 0, at = mover + kThings; i < things; i++, at += size) {
        if (!ld32(at + kThingState)) continue;
        Thing& t = g_things[at];
        t = {g_picture, ld32(at + kThingModel + 4), ld32(at + kThingDoes), {}};
        for (int k = 0; k < 3; k++) t.from[k] = ldf32(at + kThingPlace + 4 * k);
    }
    lend_steps(times(g_parts));
}
}

HLE(paintsplash, NativeRateMoverBegin) {
    const uint32_t mover = c->r[3], things = c->r[4], size = c->r[5];
    if (g_inside) return begin(c, true);
    if (!g_on) return ret(c, 1);
    const bool first = starting(size, mover);
    g_mover_rounds = std::max(g_rounds, first ? 1 : 0);
    if (!g_mover_rounds) return ret(c, 0);
    if (g_things.size() > kMostKept) std::erase_if(g_things, [](const auto& t) { return t.second.picture + kMostPictures < g_picture; });
    mover_round(mover, things, size);
    ret(c, 1);
}

// Says whether one more whole step begins in this picture.
HLE(paintsplash, NativeRateMoverEnd) {
    const uint32_t mover = c->r[3], things = c->r[4], size = c->r[5];
    if (g_nested) g_nested--;
    else if (g_inside) {
        take_steps_back();
        if (--g_mover_rounds > 0) {
            mover_round(mover, things, size);
            return ret(c, 1);
        }
    }
    ret(c, 0);
}

HLE(paintsplash, NativeRateMoverShows) {
    const uint32_t mover = c->r[3], things = c->r[4], size = c->r[5];
    if (!splits()) return;
    const int open = (g_done + g_step) % g_parts;
    const double share = open ? (double)open / g_parts : 1;
    for (uint32_t i = 0, at = mover + kThings; i < things; i++, at += size) {
        if (!ld32(at + kThingState)) continue;
        const auto t = g_things.find(at);
        if (t == g_things.end() || t->second.model != ld32(at + kThingModel + 4) || !t->second.does) continue;
        const uint32_t drawn = guest_call(c, kDrawnOf, {guest_call(c, kModelOf, {at + kThingModel})});
        for (int k = 0; k < 3; k++) {
            const double to = ldf32(at + kThingPlace + 4 * k);
            stf32(drawn + kPlaceInDrawn + 4 * k, (float)(share == 1 ? to : t->second.from[k] + (to - t->second.from[k]) * share));
        }
    }
}

namespace {
thread_local bool t_anime_clockless = false;
struct ScriptAnime {
    uint32_t obj = 0;
    bool one = false;
};
std::vector<ScriptAnime> g_script_anime;
uint32_t g_script_anime_pic = 0;
void note_script_anime(uint32_t obj, bool one) {
    std::lock_guard lock(g_lock);
    if (g_script_anime_pic != g_picture) {
        g_script_anime.clear();
        g_script_anime_pic = g_picture;
    }
    for (ScriptAnime& a : g_script_anime)
        if (a.obj == obj) {
            a.one = one;
            return;
        }
    g_script_anime.push_back({obj, one});
}
int script_anime_kind(uint32_t obj) {
    if (!g_inside) return 0;
    std::lock_guard lock(g_lock);
    if (g_script_anime_pic != g_picture) return 0;
    for (const ScriptAnime& a : g_script_anime)
        if (a.obj == obj) return a.one ? 1 : 2;
    return 0;
}
bool anime_one_picture(uint32_t obj) { return script_anime_kind(obj) == 1; }
bool anime_script_whole(uint32_t obj) { return script_anime_kind(obj) == 2; }
bool anime_half(uint32_t obj) { return half_step() && !anime_script_whole(obj); }
bool is_timer_step(uint32_t at) {
    const uint32_t timer = ld32(kTimer);
    for (size_t i = 0; i < std::size(kSteps); i++)
        if (at == timer + kSteps[i]) return true;
    return false;
}
bool has_timer_clock(uint32_t clock) {
    for (int depth = 0; depth < 8 && clock >= mem::kMem2Start && clock <= mem::kMem2End - 24 && !(clock & 3); depth++) {
        if (is_timer_step(clock + 16)) return true;
        clock = ld32(clock + 20);
    }
    return false;
}
float animeStep(uint32_t obj, uint32_t at) {
    if (anime_one_picture(obj))
        for (size_t i = 0; i < std::size(kSteps); i++)
            if (at == ld32(kTimer) + kSteps[i]) return g_kept[i];
    return ldf32(at);
}
}

HLE(paintsplash, NativeRateAnimeTurn) {
    t_anime_clockless = false;
    const uint32_t obj = c->r[31], turn = obj + 100;
    if (g_inside) note_script_anime(obj, ld32(turn) + 1 == c->r[3]);
    st32(turn, c->r[3]);
}
HLE(paintsplash, NativeRateAnimeStep_13_8) {
    t_anime_clockless = false;
    c->f[13].ps0 = c->f[13].ps1 = animeStep(c->r[31], c->r[8] + 16);
}
HLE(paintsplash, NativeRateAnimeNoClock) {
    t_anime_clockless = c->f[0].ps0 != 0.0;
    c->f[13].ps0 = c->f[13].ps1 = 1.0f;
}
HLE(paintsplash, NativeRateAnimeActorStep) {
    const uint32_t clock = c->r[12] + 396;
    float step = (float)ldf32(clock + 16);
    if (std::exchange(t_anime_clockless, false) && !has_timer_clock(clock) && g_on && (!g_inside || anime_one_picture(c->r[31])))
        step *= (float)g_step / g_parts;
    c->f[0].ps0 = c->f[0].ps1 = step;
}
HLE(paintsplash, NativeRateAnimeStep_0_10) {
    const uint32_t clock = c->r[10];
    float step = animeStep(c->r[31], clock + 16);
    if (std::exchange(t_anime_clockless, false) && !has_timer_clock(clock) && g_on && (!g_inside || anime_one_picture(c->r[31])))
        step *= (float)g_step / g_parts;
    c->f[0].ps0 = c->f[0].ps1 = step;
}

// The scripts move a figure every second picture and ask only two pictures later whether it met a wall: what it met stays known in the picture between as long as it stands still and meets nothing.
// The game clears the marks of several figures at once on two threads.
namespace {
thread_local uint32_t t_keeps = 0;
constexpr uint32_t kWalls = 0x00180000, kNormal = 916, kNewNormal = 180, kNewWall = 20, kPlace = 648, kLastPlace = 660;
bool stands(uint32_t object) { return ld32(object + kPlace) == ld32(object + kLastPlace) && ld32(object + kPlace + 8) == ld32(object + kLastPlace + 8); }
uint32_t hits(uint32_t object, uint32_t before, uint32_t kept) {
    const bool keep = splits() && !g_rounds && before & kWalls && stands(object);
    t_keeps = keep ? object : 0;
    return (before & kept & ~kWalls) | (keep ? before & kWalls : 0);
}
}

HLE(paintsplash, NativeRateHits_10_10) { c->r[10] = hits(c->r[31], c->r[10], c->r[11]); }
HLE(paintsplash, NativeRateHits_0_5) { c->r[0] = hits(c->r[28], c->r[5], ~0u); }
HLE(paintsplash, NativeRateHits_7_12) { c->r[7] = hits(c->r[30], c->r[12], ~0u); }
HLE(paintsplash, NativeRateHitNormal) {
    const uint32_t object = c->r[28], found = c->r[1] + kNewNormal;
    const bool none = ld32(c->r[1] + kNewWall) == 0 && ldf32(found) == 1 && ldf32(found + 4) == 0 && ldf32(found + 8) == 0;
    c->r[4] = none && t_keeps == object ? object + kNormal : found;
}

// A script that asks where a figure was before gets the place one whole step ago, not one picture or, for a figure that scripts move, the place where it still stands.
// Only the main thread copies the places (0225F9C4).
namespace {
constexpr uint32_t kPlaceBefore = 672, kOtherPlaceBefore = 708, kFreeOnStack = 8, kDrawnPlace = 696;
struct Place {
    uint32_t x, y, z;
    bool operator==(const Place&) const = default;
};
struct Places {
    uint32_t picture = 0;
    Place before, start, last;
};
std::unordered_map<uint32_t, Places> g_places;
uint32_t g_places_picture = 0;
Place load_place(uint32_t at) { return {ld32(at), ld32(at + 4), ld32(at + 8)}; }

uint32_t place_before(Cpu* c, uint32_t object, uint32_t usual, bool other) {
    if (!g_inside || g_places_picture + 1 != g_picture) return object + usual;
    const auto at = g_places.find(object);
    if (at == g_places.end() || at->second.picture != g_places_picture || load_place(object + kPlaceBefore) != at->second.last) return object + usual;
    const Place& p = at->second.before;
    if (other && p == load_place(object + kPlace)) return object + usual;
    const uint32_t to = c->r[1] + kFreeOnStack;
    st32(to, p.x), st32(to + 4, p.y), st32(to + 8, p.z);
    return to;
}
}

HLE(paintsplash, NativeRateKeepPlace) {
    const uint32_t object = c->r[3];
    c->f[12].ps0 = c->f[12].ps1 = ldf32(object + kDrawnPlace);
    if (!g_on || g_rounds) return;
    if (g_places.size() > kMostKept && g_places_picture != g_picture) std::erase_if(g_places, [](const auto& p) { return p.second.picture + 1 < g_picture; });
    g_places_picture = g_picture;
    const Place pb = load_place(object + kPlaceBefore), pl = load_place(object + kLastPlace);
    Places& entry = g_places[object];
    const bool chain = g_mid && entry.picture + 1 == g_picture && entry.last == pb;
    entry = {g_picture, chain ? entry.before : pb, chain ? entry.start : pl, pl};
}
HLE(paintsplash, NativeRatePlaceBefore) { c->r[3] = place_before(c, c->r[3], kPlaceBefore, false); }
HLE(paintsplash, NativeRateOtherPlaceBefore) { c->r[3] = place_before(c, c->r[3], kOtherPlaceBefore, true); }

// What an item meets (floor, walls) and what follows from it are decided once in a whole step, at its end and over its whole way, as with 30 pictures: a card out of a block is still lower than the
// top of the block in the middle of a step, as the block jumps as well, and would be put down on it. Until the step is whole the item only shows where it would stand and goes on from where it was.
namespace {
constexpr release::Code kMeets{0x022806B8}, kDecides{0x022601E0}, kFigureEnds{0x022EA860};
constexpr uint32_t kEnds = 60, kTouched = 900;  // what touches it in this picture, one bit for each kind
constexpr uint32_t kJumpTicks = 20, kJumpKind = 24, kItemMotion = 2384, kFalls = 0, kFirstCount = 16;
constexpr uint32_t kTable = 2420;
constexpr std::array<uint32_t, 2> kMet[] = {{kPlace, 3}, {884, 1}, {1324, 1}, {1352, 2}, {2648, 32}};  // what an item keeps of what it met, in words; the place comes first
struct Item {
    uint32_t picture = 0, table = 0;
    uint32_t ready = 0;  // the tick at which the first whole step after the one that made it begins
    bool open = false, swapped = false;
    uint32_t last[3] = {};  // its place at the beginning of the whole step
    std::vector<std::array<uint32_t, 3>> shown;  // where, what it was, what it shows
};
Kept<Item> g_items, g_figures, g_mario;
struct Whole {
    uint32_t object = 0, table = 0, picture = 0;
    std::array<uint32_t, 3> start = {}, now = {}, shown = {};  // the place at the beginning of the whole step and of this picture, and what the picture before showed
    std::array<uint32_t, 3> last = {};  // the last place when the whole step began
} g_whole;
std::array<uint32_t, 3> load3(uint32_t at) { return {ld32(at), ld32(at + 4), ld32(at + 8)}; }

void put_back(Kept<Item>& items) {
    for (auto& [item, i] : items) {
        if (i.picture == g_picture && !i.shown.empty()) {
            // another object at the same address, or one that the game has moved since, keeps what it has
            if (ld32(item + kTable) == i.table && std::all_of(i.shown.begin(), i.shown.begin() + 3, [](const auto& s) { return ld32(s[0]) == s[2]; })) {
                for (const auto& [at, was, shows] : i.shown)
                    if (ld32(at) == shows) st32(at, was);
            } else {
                i.picture = 0;
            }
        }
        i.shown.clear();
    }
    if (items.size() > kMostKept) std::erase_if(items, [](const auto& i) { return i.second.picture != g_picture; });
}
void put_items_back() {
    if (g_whole.object) g_whole.shown = load3(g_whole.object + kPlace);
    put_back(g_items);
    put_back(g_figures);
    put_back(g_mario);
}
void store3(uint32_t at, const std::array<uint32_t, 3>& v) {
    for (uint32_t k = 0; k < 3; k++) st32(at + 4 * k, v[k]);
}
uint32_t mario() {
    static const release::Data kPlayers{0x100B5EF0};
    uint32_t at = ld32(kPlayers);
    for (const uint32_t next : {0xCu, 0u, 4u})
        if (at < mem::kMem2Start || at >= mem::kMem2End || !(at = ld32(at + next))) return 0;
    return at >= mem::kMem2Start && at < mem::kMem2End ? at : 0;
}
void keep_mario() {
    const uint32_t object = g_on ? mario() : 0;
    if (!object) {
        g_whole = {};
        return;
    }
    const uint32_t table = ld32(object + kTable);
    const bool goes_on = g_mid && g_whole.object == object && g_whole.table == table && g_whole.picture + 1 == g_picture;
    const auto now = load3(object + kPlace);
    g_whole = {object, table, g_picture, goes_on ? g_whole.start : now, now, g_whole.shown, goes_on ? g_whole.last : load3(object + kLastPlace)};
    if (g_mid && !goes_on) g_whole.object = 0;
}
void swap_last_place(uint32_t item, Item& i) {
    i.swapped = !i.swapped;
    for (uint32_t k = 0; k < 3; k++) {
        const uint32_t at = item + kLastPlace + 4 * k, now = ld32(at);
        st32(at, std::exchange(i.last[k], now));
    }
}
bool new_to_jump(uint32_t item) {
    const auto i = g_items.find(item);
    if (i == g_items.end() || i->second.picture + 1 < g_picture || (int32_t)(g_ticks - g_step - i->second.ready) >= 0) return false;
    const uint32_t motion = ld32(item + kItemMotion), kind = motion ? ld32(motion + kJumpKind) : 0;
    return kind && !ld8(motion + kFalls) && ld32(motion + kJumpTicks) == ld32(kind + kFirstCount);
}
// Calls it with the time of the whole steps that end in this picture.
void with_whole_steps(Cpu* c, uint32_t function, std::initializer_list<uint32_t> with) {
    const bool lends = g_parts * g_wholes != g_step;
    if (lends) lend_steps(times(g_parts * g_wholes));
    guest_call(c, function, with);
    if (lends) take_steps_back();
}
}

HLE(paintsplash, NativeRateItemMeets) {
    const uint32_t world = c->r[3], item = c->r[4];
    if (!splits()) {
        guest_call(c, kMeets, {world, item});
        return;
    }
    Item& i = g_items[item];
    const uint32_t table = ld32(item + kTable);
    const bool same = i.picture == g_picture && i.table == table;
    const bool goes_on = i.picture + 1 == g_picture && i.table == table, half = goes_on && i.open;
    if (!goes_on && !same) i.ready = ((g_ticks - g_step) / g_parts + 1) * g_parts;
    i.picture = g_picture;
    i.table = table;
    i.open = half_step();
    i.swapped = false;
    if (i.open) {
        if (!same || i.shown.empty()) {
            i.shown.clear();
            if (!half)
                for (uint32_t k = 0; k < 3; k++) i.last[k] = ld32(item + kLastPlace + 4 * k);
            for (const auto& [at, words] : kMet)
                for (uint32_t k = 0; k < words; k++) i.shown.push_back({item + at + 4 * k, ld32(item + at + 4 * k)});
        }
        if (half) swap_last_place(item, i);
        guest_call(c, kMeets, {world, item});
        if (half) swap_last_place(item, i);
        for (auto& [at, was, shows] : i.shown) shows = ld32(at);
        return;
    }
    if (half) swap_last_place(item, i);
    with_whole_steps(c, kMeets, {world, item});
}

// After the move an enemy looks whether Mario is near enough or gone, and takes on another state: once, at the end of the whole step. Only a touch counts at once, it may be over at the end.
HLE(paintsplash, NativeRateItemDecides) {
    const uint32_t object = c->r[3];
    if (half_step() && splits() && !ld32(object + kTouched) && ld32(ld32(object + kTable) + kEnds) == kFigureEnds) return;
    const auto at = splits() ? g_items.find(object) : g_items.end();
    if (at == g_items.end() || at->second.picture != g_picture || at->second.table != ld32(object + kTable)) {
        guest_call(c, kDecides, {object});
        return;
    }
    Item& i = at->second;
    if (i.open) {
        for (auto& [at, was, shows] : i.shown) shows = ld32(at);  // a floor that is only a height comes after the others
        return;
    }
    with_whole_steps(c, kDecides, {object});
    if (i.swapped) swap_last_place(object, i);
}

// The same for enemies and other figures (not Mario and his companions): in open sub-steps they keep what they met in the whole step before. Their states run in every picture, as they also
// answer hits.
namespace {
constexpr release::Code kFigureMeets{0x0227EF78};
constexpr uint32_t kMeetsHow = 940, kMeetsByRays = 2, kMarks = 1324, kMarksMet = 0x001F0000, kMarksStay = 0x00010000, kFound = 912, kFoundWords = 5;  // 0x00020000 and 0x00040000: has just landed, has just left the floor

// Mario moves a body of his own from where it is to where he wants to go; it slides along the walls and stops at ceilings. All sub-steps start from where it was when the whole step began and go
// the way since then in one piece; those before the end only show where he would stand and leave the marks of what he met to the last one.
constexpr release::Code kMarioMoves{0x0227D818}, kMarioStops{0x0231BA3C};
constexpr uint32_t kBody = 944;
constexpr std::pair<uint32_t, uint32_t> kBodyKeeps[] = {{0, 0x130}, {0x41CC, 0x44E4}, {0x5534, 0x5538}};  // place, floor, walls it touches, how it moves; not its lists
void mario_moves(Cpu* c, uint32_t world, uint32_t mario) {
    const bool half = half_step();
    const float ticks = half ? (float)((g_mid ? g_done : 0) + g_step) : (float)(g_parts * g_wholes);
    const uint32_t body = ld32(mario + kBody), marks = ld32(mario + kMarks);
    Item& i = g_mario[mario];
    if (half) {
        if (i.picture != g_picture || i.shown.empty()) {
            i.shown.clear();
            for (uint32_t k = 0; k < 3; k++) i.shown.push_back({mario + kPlace + 4 * k, ld32(mario + kPlace + 4 * k)});
        }
        for (const auto& [from, to] : kBodyKeeps)
            for (uint32_t at = from; at < to; at += 4) i.shown.push_back({body + at, ld32(body + at)});
        i.picture = g_picture;
        i.table = g_whole.table;
    }
    const bool lends = ticks != g_step;
    if (lends) lend_steps(times(ticks));
    guest_call(c, kMarioMoves, {world, mario});
    if (lends) take_steps_back();
    if (!half) return;
    for (auto& [at, was, shows] : i.shown) shows = ld32(at);
    st32(mario + kMarks, (ld32(mario + kMarks) & ~kMarksMet) | (marks & kMarksStay));
}
}

HLE(paintsplash, NativeRateMarioMoves) {
    const uint32_t world = c->r[3], mario = c->r[4];
    if (splits() && !g_inside && mario == g_whole.object && g_whole.picture == g_picture) mario_moves(c, world, mario);
    else guest_call(c, kMarioMoves, {world, mario});
}

HLE(paintsplash, NativeRateFigureMeets) {
    const uint32_t world = c->r[3], figure = c->r[4];
    const uint32_t table = ld32(figure + kTable);
    // what moves by a body of its own (below kMeetsByRays) goes on from where that body is: every picture moves it by its own time
    if (!splits() || ld32(table + kEnds) != kFigureEnds || ld32(figure + kMeetsHow) < kMeetsByRays) {
        guest_call(c, kFigureMeets, {world, figure});
        return;
    }
    Item& i = g_figures[figure];
    const bool same = i.picture == g_picture && i.table == table;
    const bool goes_on = i.picture + 1 == g_picture && i.table == table, half = goes_on && i.open;
    i.picture = g_picture;
    i.table = table;
    i.open = (goes_on || same) && half_step();
    if (i.open) {
        const uint32_t marks = ld32(figure + kMarks);
        uint32_t found[kFoundWords];
        if (!same || i.shown.empty()) {
            i.shown.clear();
            for (uint32_t k = 0; k < 3; k++) {
                if (!half) i.last[k] = ld32(figure + kLastPlace + 4 * k);
                i.shown.push_back({figure + kPlace + 4 * k, ld32(figure + kPlace + 4 * k)});
            }
        }
        for (uint32_t k = 0; k < kFoundWords; k++) found[k] = ld32(figure + kFound + 4 * k);
        if (half) swap_last_place(figure, i);
        guest_call(c, kFigureMeets, {world, figure});
        if (half) swap_last_place(figure, i);
        for (auto& [at, was, shows] : i.shown) shows = ld32(at);
        for (uint32_t k = 0; k < kFoundWords; k++) st32(figure + kFound + 4 * k, found[k]);
        st32(figure + kMarks, (ld32(figure + kMarks) & ~kMarksMet) | (marks & kMarksStay));
        return;
    }
    if (half) {
        swap_last_place(figure, i);
        with_whole_steps(c, kFigureMeets, {world, figure});
        swap_last_place(figure, i);
    } else {
        guest_call(c, kFigureMeets, {world, figure});
    }
}

// Someone or something that stands in the way of Mario pushes him back in four parts of the way he has gone. In a whole step that is its whole way; the sub-steps before its end only show where he would stand.
namespace {
constexpr release::Code kMarioMeets{0x0228289C}, kMarioMeetsThing{0x022835C0}, kGroundNormal{0x0228C168}, kSlopeBegins{0x0232F480}, kAtEdge{0x02329E18};
void mario_meets(Cpu* c, uint32_t meets) {
    const uint32_t mario = c->r[3], other = c->r[4];
    const auto begins = load3(mario + kLastPlace);
    if (!splits() || g_whole.object != mario || g_whole.picture != g_picture || (begins != g_whole.now && begins != g_whole.shown)) {
        c->r[3] = guest_call(c, meets, {mario, other});
        return;
    }
    if (half_step()) {
        Item& i = g_mario[mario];
        if (i.picture != g_picture || i.shown.empty()) {
            i.shown.clear();
            for (uint32_t k = 0; k < 3; k++) i.shown.push_back({mario + kPlace + 4 * k, ld32(mario + kPlace + 4 * k)});
        }
        i.picture = g_picture;
        i.table = g_whole.table;
    }
    store3(mario + kLastPlace, g_whole.start);
    c->r[3] = guest_call(c, meets, {mario, other});
    if (load3(mario + kLastPlace) == g_whole.start) store3(mario + kLastPlace, begins);
    if (half_step())
        for (auto& [at, was, shows] : g_mario[mario].shown) shows = ld32(at);
}
}
HLE(paintsplash, NativeRateMarioMeets) { mario_meets(c, kMarioMeets); }
HLE(paintsplash, NativeRateMarioMeetsThing) { mario_meets(c, kMarioMeetsThing); }

std::vector<uint32_t> called() { return {kMarioStops, kMarioMoves, kMarioMeets, kMarioMeetsThing, kGroundNormal, kSlopeBegins, kAtEdge, kObjectOf, kMoveAlong, kMeets, kDecides, kFigureMeets}; }

// A new item stands still for one picture before it jumps: here to the end of the whole step that made it.
HLE(paintsplash, NativeRateItemBorn) {
    if (!splits() || !new_to_jump(c->r[3])) st8(c->r[3] + 2435, (uint8_t)c->r[11]);
}

HLE(paintsplash, NativeRateItemMoves) {
    const bool waits = splits() && new_to_jump(c->r[3]);
    cr_set_s(c, 0, !waits, 0);
}

// A picture that ends in the middle of a whole step finds no floor for an item that rises or has not jumped yet.
HLE(paintsplash, NativeRateItemFloor) {
    const uint32_t item = c->r[25];
    if (splits() && g_open && (ldf32(item + kPlace + 4) > ldf32(item + kLastPlace + 4) || new_to_jump(item))) c->r[3] = 0;
    cr_set_s(c, 0, (int32_t)c->r[3], 0);
}

// Mario gets faster by a fixed part of his full speed in every picture of the game: once in a whole step, and the way of all its parts is gone with the speed it then has.
namespace {
constexpr uint32_t kRunSpeed = 0x350;
struct RunSpeed {
    uint32_t picture = 0;
    float begin = 0, shown = 0;
};
Kept<RunSpeed> g_run_speeds;
}
HLE(paintsplash, NativeRateRunSpeed) {
    float speed = ldf32(c->r[3] + kRunSpeed);
    if (splits()) {
        std::lock_guard lock(g_lock);
        RunSpeed& s = g_run_speeds[c->r[3]];
        if (g_rounds || !kept_from_half(s.picture) || s.shown != speed) s.begin = speed;
        s.picture = g_picture;
        speed = s.begin;
    }
    c->f[1].ps0 = c->f[1].ps1 = speed;
}
HLE(paintsplash, NativeRateRunSpeedSet) {
    if (splits()) {
        std::lock_guard lock(g_lock);
        g_run_speeds[c->r[3]].shown = (float)c->f[1].ps0;
    }
    stf32(c->r[3] + kRunSpeed, (float)c->f[1].ps0);
}

// In the air he goes with the speed he had when the whole step began, also when he loses it in the first of its parts.
HLE(paintsplash, NativeRateAirSpeed) {
    constexpr uint32_t kSpeed = 0xD4;
    static uint32_t object = 0, kept = 0;
    static float begin = 0;
    float speed = ldf32(c->r[27] + kSpeed);
    if (splits()) {
        if (object != c->r[27] || (kept != g_picture && (g_rounds || !kept_from_half(kept)))) begin = speed;
        object = c->r[27];
        kept = g_picture;
        speed = begin;
    }
    c->f[12].ps0 = c->f[12].ps1 = speed;
}

namespace {
bool kept_whole(uint32_t mario) { return g_whole.object == mario && g_whole.picture == g_picture; }
// how much of a whole step has gone since g_whole.last (without it: in this picture)
double steps_gone(bool kept) { return (double)(kept && g_mid ? g_done + g_step : g_step) / g_parts; }
}

// In a fall he stops when he lets go of the stick and has gone less than half of his way in a step, on a slope when he hardly moves any more: a part of a step is always less.
// Asked when the whole step ends, for its whole way.
namespace {
void stops(Cpu* c, uint32_t mario, int way, int limit, double limit_ticks, bool squares) {
    double gone = c->f[way].ps0, least = c->f[limit].ps0;
    if (splits()) {
        if (half_step()) return cr_set_f(c, 0, 1, 0);
        const bool kept = kept_whole(mario);
        const double part = steps_gone(kept);
        if (kept) {
            auto went = [&](int k) { return ldf32(mario + kPlace + 4 * k) - std::bit_cast<float>(g_whole.last[k]); };
            const float x = went(0), z = went(2);
            gone = squares ? (double)x * x + (double)z * z : std::sqrt((double)x * x + (double)z * z);
        }
        gone = (float)(gone / (squares ? part * part : part));
        least = (float)(least * limit_ticks);
    }
    cr_set_f(c, 0, gone, least);
}
}
HLE(paintsplash, NativeRateAirStops) { stops(c, c->r[31], 11, 12, 1, true); }
HLE(paintsplash, NativeRateSlopeStops) { stops(c, c->r[31], 1, 10, (double)g_parts / g_step, false); }

// Whether a slide begins is asked on the ground on which he stands when a whole step begins, and the time he has been on the slope grows by the whole step.
HLE(paintsplash, NativeRateSlopeBegins) { c->r[3] = splits() && !g_rounds ? 0 : guest_call(c, kSlopeBegins, {c->r[3], c->r[4]}); }
HLE(paintsplash, NativeRateSlopeTime) { c->f[13].ps0 = c->f[13].ps1 = (float)(c->f[13].ps0 + c->f[0].ps0 * (splits() ? (double)g_parts * g_rounds / g_step : 1)); }

// Whether he runs against the end of the ground is asked where he stands at the end of a whole step, before the wall pushes him back: inside one he has not gone far enough.
HLE(paintsplash, NativeRateAtEdge) {
    static uint32_t kept = 0, answer = 0;
    if (g_wholes || kept + 1 != g_picture) answer = guest_call(c, kAtEdge, {c->r[3]});
    kept = g_picture;
    c->r[3] = answer;
}
HLE(paintsplash, NativeRateEdgeTime) { c->r[12] += splits() ? g_wholes : 1; }

// On a ledge he waits a moment before he walks: in the step in which that is over he goes his whole way.
HLE(paintsplash, NativeRateWalkWaits) {
    double left = ldf32(c->r[29] + 480);
    if (splits() && half_step()) left -= ldf32(c->r[12] + 136) * (double)(g_parts - g_done - g_step) / g_step;
    c->f[13].ps0 = c->f[13].ps1 = (float)left;
}

// Mario and all other figures change their state (from standing to walking to running) at the beginning of a picture of the game: a change asked for inside a whole step waits for the next one.
HLE(paintsplash, NativeRateStateWaits) {
    constexpr uint32_t kLocked = 0x564;
    static thread_local uint32_t seen = 0, asked = 0;  // the picture in which this was asked last, for whom: a change that is to happen at once comes here again; figures run on several threads
    const bool again = asked == c->r[29] && seen == g_picture;
    seen = g_picture;
    asked = c->r[29];
    if (splits() && !again && !g_rounds && c->r[11] != c->r[3]) {
        cr_set_u(c, 0, 0, 0);
        return;
    }
    st8(c->r[29] + kLocked, (uint8_t)c->r[30]);
}

// Events and battles that ask him to stop do so after his own step: he does it when the next whole step begins, not already in its next part.
// There he would also fall, as the floor goes while the change of what he does still waits.
HLE(paintsplash, NativeRateMarioStopped) {
    if (!splits() || g_rounds || c->r[3] != mario()) guest_call(c, kMarioStops, {c->r[3]});
}

// A whole step goes along the ground on which Mario stood when it began, also where a slope begins in the middle of it.
HLE(paintsplash, NativeRateRunGround) {
    static uint32_t kept = 0, found = 0;
    static std::array<uint32_t, 3> normal;
    const uint32_t to = c->r[3];
    if (g_rounds || !kept_from_half(kept)) {
        if (kept != g_picture || !splits()) {
            c->r[3] = found = guest_call(c, kGroundNormal, {to, c->r[4]});
            if (!splits()) return;
            normal = load3(to);
            kept = g_picture;
        }
    } else {
        kept = g_picture;
    }
    store3(to, normal);
    c->r[3] = found;
}

// Quicksand catches a falling item at the end of a whole step, not in between: there the item would begin to sink too early.
HLE(paintsplash, NativeRateSandCatches) {
    cr_set_f(c, 0, half_step() ? c->f[1].ps0 : c->f[30].ps0, c->f[1].ps0);
}

HLE(paintsplash, NativeRateScriptStep) {
    const uint32_t own = ld32(arg(c, 0) + 100);
    float step = ldf32(own ? own + 16 : ld32(kTimer) + 88);
    if (g_on && !g_inside) {
        step *= factor();
    }
    c->f[1].ps0 = c->f[1].ps1 = step;
}

namespace {
constexpr uint32_t kPlaceX = kPlace, kPlaceZ = kPlace + 8;
struct Partner {
    uint32_t object = 0, picture = 0, waited = 0, whole = 0;  // the pictures in which it was moved, waited at a wall, had parts of a whole step left that it took at once
    int whole_left = 0;  // so many parts
    float x = 0, z = 0, push_x = 0, push_z = 0;
};
Partner g_partners[32];
Partner& partner(uint32_t object) {
    Partner* oldest = g_partners;
    for (Partner& p : g_partners) {
        if (p.object == object) return p;
        if (p.picture < oldest->picture) oldest = &p;
    }
    *oldest = {object};
    return *oldest;
}
}

// A partner gets onto a stair when one step carries the middle over its edge, or the wall pushes the partner back: at a wall the step stays as long as with 30 pictures, once per whole step,
// and starts where the partner stood before extra sub-step wall pushes. The wall has pushed when the last place of the picture before, taken after the walls, is not the one the partner walked to:
// a floor that carries the partner moves it later.
HLE(paintsplash, NativeRatePartnerStep) {
    float step = (float)(c->f[12].ps0 * c->f[13].ps0);
    Partner& p = partner(c->r[31]);
    const float e = each();
    const bool next = p.picture + 1 == g_picture, sub = e < 1.0f, half = next && sub, waited = next && p.waited + 1 == g_picture;
    const float whole = sub && e > 0.0f ? step / e : step;  // after a late picture the step is a whole one already
    const float dx = ldf32(p.object + kLastPlace) - p.x, dz = ldf32(p.object + kLastPlace + 8) - p.z;
    const float x = (waited ? p.push_x : 0) + dx, z = (waited ? p.push_z : 0) + dz, way = std::hypot(x, z);
    const bool pushed = waited || (half && way > 0.001f);
    if (waited && g_rounds && way < whole * c->f[1].ps0) stf32(p.object + kPlaceX, ldf32(p.object + kPlaceX) - x), stf32(p.object + kPlaceZ, ldf32(p.object + kPlaceZ) - z);
    if (pushed && !g_rounds) {
        p.waited = g_picture;
        p.push_x = waited ? x : 0;
        p.push_z = waited ? z : 0;
    } else {
        p.push_x = p.push_z = 0;
    }
    const int left = next && g_mid && p.whole + 1 == g_picture ? p.whole_left : 0, use = std::min(left, g_step);
    p.whole_left = left - use;
    if (pushed) {
        step = g_rounds ? whole : 0;
        if (g_rounds && half_step()) p.whole_left = g_parts - g_done - g_step;
    } else if (use > 0) {
        step *= (float)(g_step - use) / g_step;
    }
    if (p.whole_left) p.whole = g_picture;
    c->f[30].ps0 = c->f[30].ps1 = step;
}
HLE(paintsplash, NativeRatePartnerStands) {
    Partner& p = partner(c->r[30]);
    p.picture = g_picture;
    p.x = ldf32(p.object + kPlaceX), p.z = ldf32(p.object + kPlaceZ);
    c->r[28] = ld32(c->r[1] + 0x48);
}

namespace {
const Buttons& of_last() { return g_mid && g_rounds ? g_first_before : g_first; }
}
HLE(paintsplash, NativeRatePressed) { c->r[3] = g_last ? of_last().pressed : ld32(c->r[12] + kPressed) | (g_inside ? before(g_pressed) : 0); }
HLE(paintsplash, NativeRateReleased) { c->r[3] = g_last ? of_last().released : ld32(c->r[12] + kReleased) | (g_inside ? before(g_released) : 0); }

HLE(paintsplash, NativeRateTouches) {
    const uint32_t kept = ld32(c->r[31] + kTouches);
    const uint32_t shift = splits() && g_step < g_parts ? uint32_t(2 * g_split - 2) : 0;  // the way of the last two whole steps
    c->r[0] = std::max(kept, shift) - shift;
}

// A movement of a figure (animation) shows its first picture for a whole step, and what comes after its end or after its start over begins when the step is whole.
HLE(paintsplash, NativeRateMovementBegun) { st8(c->r[31] + kJustBegun, anime_half(c->r[31])); }
bool over_waits(uint8_t over) { return over & kOverSoon && ((g_picture - over) & 0x7F) <= g_picture - g_began; }  // it ended in the whole step that is still open
HLE(paintsplash, NativeRateMovementOver) {
    const uint32_t obj = c->r[31], at = obj + kOver;
    const uint8_t before = ld8(at);
    const bool waits = over_waits(before);
    st8(at, !anime_half(obj) || (before && !waits) ? 1 : waits ? before : kOverSoon | (g_picture & 0x7F));
}
HLE(paintsplash, NativeRateMovementLooped) {
    const uint32_t obj = c->r[31];
    st8(obj + kLooped, anime_half(obj) ? kLoopsSoon : 1);
}
HLE(paintsplash, NativeRateLoopedOver) {
    const uint32_t obj = c->r[31], over = obj + kOver, looped = obj + kLooped;
    const bool hold = g_mid && anime_half(obj);
    if ((ld8(over) & kOverSoon) && !(hold && over_waits(ld8(over)))) st8(over, 1);
    const bool half_rate = each() != 1.0f || (g_on && g_inside && anime_one_picture(obj) && g_step < g_parts);
    const uint8_t l = ld8(looped);
    st8(looped, l == kLoopsSoon ? (hold ? kLoopsSoon : 1) : l == 1 && half_rate ? kLoopedBefore : 0);
}
HLE(paintsplash, NativeRateIsOver) {
    const uint8_t over = ld8(c->r[12] + kOver);
    c->r[3] = over & kOverSoon ? g_inside || !over_waits(over) : over;
}

HLE(paintsplash, NativeRateLooped) {
    const uint8_t looped = ld8(c->r[12] + kLooped);
    c->r[3] = looped == 1 || (looped == kLoopedBefore && g_inside);
}

// The pot thrown back moves first and loses speed after it, once in a whole step. The game's loop runs once for every whole step, also for a sub-step.
constexpr double kPotKeeps = 0.85;
HLE(paintsplash, NativeRateSlowingTicks) {
    const double ticks = ldf32(c->r[12] + 136);
    const int finish = std::min(g_step, g_parts - g_done), missed = visit(c->r[31] + 68).missed_ticks;
    c->f[30].ps0 = c->f[30].ps1 = (float)(splits() && g_mid ? ticks * (finish + missed + kPotKeeps * (g_step - finish)) / g_step : ticks);
}
inline double int_pow(double base, int n) {
    if (n == 0) return 1.0;
    if (n == 1) return base;
    if (n == 2) return base * base;
    return std::pow(base, n);
}
HLE(paintsplash, NativeRateSlowAfter_9_10) {
    const bool first = std::fabs(c->f[8].ps0 + 1 - c->f[30].ps0 / 2) < 0.001;
    c->f[9].ps0 = c->f[9].ps1 = (float)(c->f[9].ps0 * (!splits() ? c->f[10].ps0 : first ? int_pow(c->f[10].ps0, g_wholes) : 1));
}
HLE(paintsplash, NativeRatePotWay) {
    const uint32_t at = c->r[31] + 20;
    const double speed = ldf32(at), seen = over_picture(at, speed), way = c->f[10].ps0 * c->f[30].ps0 * (units(at + 1) / each());
    c->f[0].ps0 = c->f[0].ps1 = (float)(seen == speed ? way : way * seen / speed);
}
HLE(paintsplash, NativeRateStillGoes) {
    const double speed = c->f[31].ps0, least = c->f[13].ps0;
    cr_set_f(c, 0, speed > 0 && turns(c->r[31] + 20) == 0 ? std::max(speed, 2 * least) : speed, least);
}

// The way of the last whole step: in later sub-steps that is the way since the start of the whole step.
namespace {
float bits_f32(uint32_t v) {
    float f;
    memcpy(&f, &v, sizeof f);
    return f;
}
// Where the figure stood when the whole step began, unless something else has put it elsewhere since.
const Place* start_of_step(uint32_t object) {
    const auto at = g_places.find(object);
    return at != g_places.end() && at->second.picture == g_picture && load_place(object + kPlaceBefore) == at->second.last ? &at->second.start : nullptr;
}
double way_of_step(uint32_t object, double measured, bool with_height) {
    if (!splits() || !g_mid) return measured / each();
    if (const Place* start = start_of_step(object)) {
        const Place& s = *start;
        const double x = ldf32(object + kPlaceX) - bits_f32(s.x), z = ldf32(object + kPlaceZ) - bits_f32(s.z);
        const double y = with_height ? ldf32(object + kPlace + 4) - bits_f32(s.y) : 0;
        return std::sqrt(x * x + y * y + z * z) * g_parts / (g_done + g_step);
    }
    const double x = ldf32(object + kPlaceX) - ldf32(object + kPlaceBefore), z = ldf32(object + kPlaceZ) - ldf32(object + kPlaceBefore + 8);
    const double y = with_height ? ldf32(object + kPlace + 4) - ldf32(object + kPlaceBefore + 4) : 0;
    return std::sqrt(x * x + y * y + z * z) * g_parts / (g_step + g_step_before);
}
}
HLE(paintsplash, NativeRateWay) {
    const double squares = c->f[11].ps0 * c->f[11].ps0 + c->f[0].ps0;
    const double way = splits() ? way_of_step(c->r[30], std::sqrt(squares), true) : 0;
    c->f[10].ps0 = c->f[10].ps1 = (float)(splits() ? way * way : squares);
}
HLE(paintsplash, NativeRateWholeStepSpeed) {
    c->f[1].ps0 = c->f[1].ps1 = (float)way_of_step(c->r[31], c->f[1].ps0, false);
    c->r[3] = c->r[31];
}

// In poison the game keeps the directions of the last whole steps: later sub-steps complete the one the first sub-step wrote.
HLE(paintsplash, NativeRateWholeWay) {
    const uint32_t at = c->r[31] + 396;
    c->f[9].ps0 = c->f[9].ps1 = (float)(c->f[29].ps0 / c->f[1].ps0);
    if (!splits()) return;
    const bool again = turns(at) == 0;
    std::lock_guard lock(g_lock);
    Way& w = g_ways[at];
    if (again && kept_from_half(w.picture)) {
        const double x = c->f[31].ps0 + w.x, y = c->f[30].ps0 + w.y, z = c->f[27].ps0 + w.z, way = std::sqrt(x * x + y * y + z * z);
        if (g_open) w = {g_picture, x, y, z};
        if (way > 0) {
            c->f[31].ps0 = c->f[31].ps1 = (float)x, c->f[30].ps0 = c->f[30].ps1 = (float)y, c->f[27].ps0 = c->f[27].ps1 = (float)z;
            c->f[9].ps0 = c->f[9].ps1 = (float)(1 / way);
        }
    } else {
        w = {g_picture, c->f[31].ps0, c->f[30].ps0, c->f[27].ps0};
    }
}
HLE(paintsplash, NativeRateWaySlot) {
    const uint32_t ring = c->r[31], at = ld32(ring + 396);
    c->r[7] = turns(ring + 396) ? at : (at ? at : ld32(ring + 404)) - 1;
}
// A late picture in which two whole steps begin writes its direction for both.
HLE(paintsplash, NativeRateWaysGoOn) {
    const uint32_t ring = c->r[31], most = c->r[0];
    uint32_t at = c->r[12] + 1;
    if (splits()) {
        at = c->r[12];
        for (int left = turns(ring + 396); left > 0; left--) {
            const uint32_t slot = ring + 12 + 12 * at;
            stf32(slot, (float)c->f[31].ps0), stf32(slot + 4, (float)c->f[30].ps0), stf32(slot + 8, (float)c->f[27].ps0);
            at = at + 1 < most ? at + 1 : 0;
        }
    }
    c->r[12] = at;
}
HLE(paintsplash, NativeRateWaysKept) { c->r[12] = splits() ? std::min(c->r[12] + turns(c->r[31] + 396), c->r[0]) : c->r[12] + 1; }
namespace {
// Poison that begins in a later sub-step slows the walk from the start of the whole step as well: the game reads the last place from the stack.
void walked_in_poison(Cpu* c) {
    if (!starts_late(c->r[30] + 24)) return;
    if (const Place* start = start_of_step(c->r[31])) {
        st32(c->r[1] + 8, start->x), st32(c->r[1] + 12, start->y), st32(c->r[1] + 16, start->z);
        return;
    }
    for (uint32_t i = 0; i < 12; i += 4) st32(c->r[1] + 8 + i, ld32(c->r[31] + kPlaceBefore + i));
}
double step_first(Cpu* c, uint32_t timer) {
    const double step = ldf32(timer + 136);
    return splits() ? step * g_parts * turns(c->r[30] + 24) / g_step : step;
}
}
HLE(paintsplash, NativeRateStepFirst_12_6) { c->f[12].ps0 = c->f[12].ps1 = (float)step_first(c, c->r[6]); }
HLE(paintsplash, NativeRateStepFirst_30_6) {
    walked_in_poison(c);
    c->f[30].ps0 = c->f[30].ps1 = (float)step_first(c, c->r[6]);
}
#define NATIVE_RATE_WAY_OF(to, speed, share)                                                       \
    HLE(paintsplash, NativeRateWayOf_##to##_##speed##_##share) {                                  \
        c->f[to].ps0 = c->f[to].ps1 = (float)(c->f[speed].ps0 * over_picture(c->r[30] + 24, c->f[share].ps0) * units(c->r[30] + 24)); \
    }
NATIVE_RATE_WAY_OF(9, 1, 30)
NATIVE_RATE_WAY_OF(9, 8, 10)
#define NATIVE_RATE_RIDE_WAY(to, share)                                                            \
    HLE(paintsplash, NativeRateRideWay_##to##_##share) {                                          \
        c->f[to].ps0 = c->f[to].ps1 = (float)(c->f[share].ps0 * over_picture(c->r[30] + 80, c->f[30].ps0) * units(c->r[30] + 80)); \
    }
NATIVE_RATE_RIDE_WAY(12, 11)
NATIVE_RATE_RIDE_WAY(12, 13)
// The place at the end of a whole step is the one at its beginning and the way of all its parts in one sum, as at Native 30: rounded once.
namespace {
struct Sum {
    uint32_t picture = 0;
    float begin = 0, shown = 0;
    double way = 0;
};
Kept<Sum> g_sums;
float sum_of_step(uint32_t key, float now, double way) {
    if (!splits()) return (float)(now + way);
    std::lock_guard lock(g_lock);
    if (g_sums.size() > kMostKept) std::erase_if(g_sums, [](const auto& s) { return s.second.picture + 1 < g_picture; });
    Sum& s = g_sums[key];
    if (!kept_from_half(s.picture) || s.shown != now || g_done + g_step > g_parts) s = {0, now};
    s.way += way;
    s.picture = g_picture;
    return s.shown = (float)(s.begin + s.way);
}
}
HLE(paintsplash, NativeRateRideX) { c->f[10].ps0 = c->f[10].ps1 = sum_of_step(c->r[30] + 72, (float)c->f[10].ps0, c->f[29].ps0); }
HLE(paintsplash, NativeRateRideZ) { c->f[8].ps0 = c->f[8].ps1 = !splits() ? ppc_madds(c->f[12].ps0, c->f[26].ps0, c->f[8].ps0, 0, 0) : sum_of_step(c->r[30] + 76, (float)c->f[8].ps0, c->f[12].ps0 * c->f[26].ps0); }
// After a step the ride leaves the directions it must not take. When that was before the end of the step, the rest of it still goes the way of the whole step.
namespace {
struct Direction {
    uint32_t ride = 0, picture = 0;
    float before = 0;
} g_direction;
}
HLE(paintsplash, NativeRateRideJumps) {
    const uint32_t at = c->r[30] + 36;
    if (splits() && g_open) {
        const bool keep_before = g_direction.ride == c->r[30] && kept_from_half(g_direction.picture);
        g_direction = {c->r[30], g_picture, keep_before ? g_direction.before : (float)ldf32(at)};
    }
    stf32(at, (float)c->f[25].ps0);
}
HLE(paintsplash, NativeRateRideDirection) {
    Direction& d = g_direction;
    const bool kept = g_done + g_step <= g_parts && d.ride == c->r[30] && kept_from_half(d.picture);
    if (kept && g_open) d.picture = g_picture;
    c->f[27].ps0 = c->f[27].ps1 = kept ? d.before : ldf32(c->r[30] + 36);
}

// The wind is as strong as it is where a figure stands after a whole step without the wind: each subsequent sub-step takes the open push back and pushes up to the end of the whole step.
namespace {
struct Push {
    uint32_t picture = 0, taken = 0;
    double force = 0, rest = 1;  // the force of now, and the share of the push that belongs to a whole step still open
    float x = 0, y = 0, z = 0;
    float kept[3], shown[3];  // the place without what only shows a part of a whole step, and with it
};
Kept<Push> g_pushes;
}
HLE(paintsplash, NativeRateWindTakenBack) {
    st32(c->r[31] + 40, c->r[28]);
    if (!splits()) return;
    const uint32_t figure = c->r[4];
    std::lock_guard lock(g_lock);
    const auto at = g_pushes.find(figure);
    if (at == g_pushes.end() || !kept_from_half(at->second.picture)) return;
    Push& p = at->second;
    const float way[] = {p.x, p.y, p.z};
    for (uint32_t i = 0; i < 3; i++) {
        const float now = ldf32(figure + kPlace + 4 * i);
        stf32(figure + kPlace + 4 * i, now == p.shown[i] ? p.kept[i] : now - way[i]);
    }
    p.picture = 0;
    p.taken = g_picture;
}
HLE(paintsplash, NativeRateWind) {
    double push = c->f[11].ps0 >= 0 ? c->f[10].ps0 : c->f[0].ps0;
    if (splits()) {
        const bool late = starts_late(c->r[31]);
        std::lock_guard lock(g_lock);
        Push& p = g_pushes[c->r[31]];
        const double force = push;
        const int ticks = g_done + g_step, rem = ticks % g_parts;
        if (p.taken == g_picture || late) {
            if (ticks < g_parts) push = force * ticks / g_parts;
            else push = (ticks > g_parts && p.taken == g_picture ? (p.force * g_done + force * (g_parts - g_done)) / g_parts : force) + force * (ticks - g_parts) / g_parts;
        } else {
            push *= each();
        }
        p.force = force;
        p.rest = push != 0 && rem ? (force * rem / g_parts) / push : 0;
    }
    c->f[10].ps0 = c->f[10].ps1 = (float)push;
}
HLE(paintsplash, NativeRateWindPushes) {
    stf32(c->r[1] + 28, (float)c->f[11].ps0);
    if (!splits() || !g_open) return;
    std::lock_guard lock(g_lock);
    Push& p = g_pushes[c->r[31]];
    const double k = p.rest;
    p.x = (float)(ldf32(c->r[1] + 8) * k), p.y = (float)(ldf32(c->r[1] + 12) * k), p.z = (float)(ldf32(c->r[1] + 16) * k);
    for (uint32_t i = 0; i < 3; i++) {
        const float place = ldf32(c->r[31] + kPlace + 4 * i), way = ldf32(c->r[1] + 8 + 4 * i);
        p.kept[i] = (float)(place + way * (1 - k)), p.shown[i] = place + way;
    }
    p.picture = g_picture;
}
// What sways in the wind takes one entry of a table for every whole step. Open sub-steps interpolate between the previous and current entry.
struct Sway {
    uint32_t picture = 0;
    float before = 0;
};
Kept<Sway> g_sways;
uint32_t sway_entry(float phase, uint32_t entries) {
    const uint32_t n = phase >= 0.0f && phase < 2147483648.0f ? (uint32_t)phase : ~0u;
    return n < entries ? n : ~0u;
}
HLE(paintsplash, NativeRateWindGoesOn) {
    const float growth = (float)c->f[11].ps0;
    float phase = (float)c->f[12].ps0;
    if (!splits()) {
        phase += growth;
    } else if (g_rounds) {
        std::lock_guard lock(g_lock);
        Sway& sway = g_sways[c->r[4]];
        for (int k = 0; k < g_rounds; k++) {
            if (sway_entry(phase, ld32(c->r[5] + 8)) == ~0u) phase = 0;
            sway = {g_picture, phase};
            phase += growth;
        }
    } else {
        std::lock_guard lock(g_lock);
        const auto sway = g_sways.find(c->r[4]);
        if (sway != g_sways.end() && kept_from_half(sway->second.picture)) sway->second.picture = g_picture;
    }
    c->f[12].ps0 = c->f[12].ps1 = phase;
}
HLE(paintsplash, NativeRateWindRot) {
    const uint32_t out = c->r[3], phase_at = c->r[4], table = ld32(c->r[5] + 4), entries = ld32(c->r[5] + 8);
    float before = 0;
    bool half = splits() && g_open && entries;
    if (half) {
        std::lock_guard lock(g_lock);
        const auto sway = g_sways.find(phase_at);
        half = sway != g_sways.end() && sway->second.picture == g_picture;
        if (half) before = sway->second.before;
    }
    cr_set_s(c, 0, !half, 0);
    if (!half) return;
    uint32_t now = sway_entry((float)ldf32(phase_at), entries);
    if (now == ~0u) stf32(phase_at, 0), now = 0;
    const uint32_t last = sway_entry(before, entries);
    const double t = (double)((g_done + g_step) % g_parts) / g_parts;
    for (uint32_t i = 0; i < 12; i += 4) stf32(out + i, (float)(ldf32(table + last * 12 + i) * (1 - t) + ldf32(table + now * 12 + i) * t));
}

// Ends that belong to the end of a whole step: a partner that arrives, and something that has sunk.
HLE(paintsplash, NativeRateArrives) {
    if (!whole() && c->f[1].ps0 > 0) c->f[30].ps0 = c->f[30].ps1 = std::min(c->f[30].ps0, c->f[1].ps0);
    cr_set_f(c, 0, c->f[1].ps0, c->f[30].ps0);
}
HLE(paintsplash, NativeRateSinks) {
    double left = (float)(c->f[1].ps0 - c->f[30].ps0 * each());
    if (!whole() && left < c->f[31].ps0) {
        left = c->f[31].ps0;
        c->f[30].ps0 = c->f[30].ps1 = (float)((c->f[1].ps0 - left) / each());
    }
    c->f[0].ps0 = c->f[0].ps1 = left;
}
// Mario goes up into a cutout and down out of it, a flag falls: the game changes the state as soon as the way passes its end
namespace {
void goes_to(Cpu* c, int place, bool up, double way, double end) {
    double to = (float)(c->f[place].ps0 + (up ? way : -way) * each());
    if (!whole()) to = up ? std::min(to, end) : std::max(to, end);
    c->f[place].ps0 = c->f[place].ps1 = to;
}
}
HLE(paintsplash, NativeRateCutoutUp) {
    c->f[2].ps0 = c->f[0].ps0;
    goes_to(c, 2, true, c->f[13].ps0, ldf32(c->r[31] + 0x14));
}
HLE(paintsplash, NativeRateCutoutDown) { goes_to(c, 2, false, c->f[0].ps0, ldf32(c->r[29] + 0x70)); }
HLE(paintsplash, NativeRateFlagFalls) { goes_to(c, 29, false, c->f[11].ps0, ldf32(c->r[30] + 0x28)); }
HLE(paintsplash, NativeRatePushApart) { c->f[1].ps0 = c->f[1].ps1 = (float)(c->f[29].ps0 * (splits() ? g_wholes : 1)); }

// The jumps and falls of the battle change the speed once for every whole tick: a step that is shorter goes its share of that tick's way with the same speed.
namespace {
template <class Begins, class Moves, class Ends> void through_ticks(double ticks, Begins begins, Moves moves, Ends ends) {
    constexpr double kNear = 1e-6;
    const double all = ticks * g_parts / g_step, parts_of_tick = g_parts / all;  // the ticks of a whole step, the last one may be shorter
    for (int step = 0; step < g_done + g_step; step += g_parts) {
        const double from = std::max(g_done - step, 0), to = std::min(g_done + g_step - step, g_parts);
        for (int i = 0; i < all - kNear; i++) {
            const double tick = std::min(1.0, all - i), first = i * parts_of_tick, last = (i + tick) * parts_of_tick;
            const double a = std::max(from, first), b = std::min(to, last);
            if (b - a < kNear) continue;
            if (a - first < kNear) begins(tick);
            moves((b - a) / (last - first), tick);
            if (last - b < kNear) ends(tick);
        }
    }
}
constexpr float kGravity = 0.07f;
}
HLE(paintsplash, NativeRateBattleFall) {
    const float ticks = (float)c->f[1].ps0;
    const bool ours = short_steps() && !g_inside && ticks > 0;
    if (ours) {
        const uint32_t speed_at = c->r[30] + 300;
        float speed = ldf32(speed_at);
        double y = c->f[28].ps0;
        through_ticks(
            ticks, [&](double tick) { speed = (float)(speed + kGravity * tick); }, [&](double share, double) { y -= speed * share; }, [](double) {});
        stf32(speed_at, speed);
        c->f[28].ps0 = c->f[28].ps1 = (float)y;
    }
    cr_set_s(c, 0, ours, 0);
}
HLE(paintsplash, NativeRateBattleJump) {
    constexpr uint32_t kFlags = 288, kRises = 32, kSinks = 64;
    const float ticks = (float)c->f[1].ps0;
    const bool ours = short_steps() && !g_inside && ticks > 0;
    if (ours) {
        const uint32_t flags = c->r[31] + kFlags, jump = c->r[29];
        float speed = ldf32(jump + 80), left = ldf32(jump + 108);
        const float gravity = ldf32(jump + 76);
        double y = c->f[30].ps0;
        through_ticks(
            ticks, [](double) {},
            [&](double share, double tick) {
                if (speed != 0) st32(flags, ld32(flags) | (speed > 0 ? kRises : kSinks));
                y += speed * tick * share;
                left = (float)(left - tick * share);
            },
            [&](double tick) {
                speed = (float)(speed - gravity * tick);
                if (speed < 0) y = std::max(y, 0.0);
            });
        stf32(jump + 80, speed), stf32(jump + 108, left);
        c->f[30].ps0 = c->f[30].ps1 = (float)(speed < 0 ? std::max(y, 0.0) : y);
    }
    cr_set_s(c, 0, ours, 0);
}

// In the air Mario's speed is the way of one picture; the speed he jumped off with is the way of a whole step.
HLE(paintsplash, NativeRateFasterThanJump) { cr_set_f(c, 0, c->f[31].ps0, (float)(c->f[12].ps0 * each())); }
// What counts whole ticks of 1/60 s gets them in the pictures in which one is complete: the game cuts the part of a tick off.
namespace {
int full_ticks() { return (g_done + g_step) * 2 / g_parts - g_done * 2 / g_parts; }
double whole_ticks(double ticks) { return splits() ? ticks * full_ticks() * g_parts / (2 * g_step) : ticks; }
void put_int(Cpu* c, int reg, double value) {
    const uint64_t bits = 0xFFF8000000000000ull | (uint32_t)(int32_t)std::clamp(value, -2147483648.0, 2147483647.0);
    memcpy(&c->f[reg].ps0, &bits, sizeof bits);
}
}
#define NATIVE_RATE_COUNT(to, now, ticks) \
    HLE(paintsplash, NativeRateCount_##to##_##now##_##ticks) { put_int(c, to, (float)(c->f[now].ps0 + whole_ticks(c->f[ticks].ps0))); }
NATIVE_RATE_COUNT(10, 13, 7)
NATIVE_RATE_COUNT(12, 11, 30)
#define NATIVE_RATE_WHOLE_TICKS(to, now, ticks) \
    HLE(paintsplash, NativeRateWholeTicks_##to##_##now##_##ticks) { c->f[to].ps0 = c->f[to].ps1 = (float)(c->f[now].ps0 + whole_ticks(c->f[ticks].ps0)); }
NATIVE_RATE_WHOLE_TICKS(0, 0, 31)
NATIVE_RATE_WHOLE_TICKS(13, 0, 1)
// The battle notes the buttons once for every tick; what is pressed in a picture without a whole tick goes into the next entry.
HLE(paintsplash, NativeRateButtonEntries) {
    static uint32_t object = 0, picture = 0, pressed = 0;
    put_int(c, 0, whole_ticks(c->f[1].ps0));
    if (!splits()) return;
    if (object == c->r[31] && picture + 1 == g_picture) c->r[29] |= pressed;
    object = c->r[31], picture = g_picture, pressed = full_ticks() ? 0 : c->r[29];
}
// With steps longer than two ticks a partner may stay further behind; fractional sub-ticks must not count as the opposite.
HLE(paintsplash, NativeRatePartnerFar) {
    const double step = g_on ? std::max(c->f[11].ps0, 2.0) : c->f[11].ps0;
    c->f[11].ps0 = c->f[11].ps1 = (float)(step * c->f[12].ps0 - c->f[0].ps0);
}

// Everything that jumps or falls: Mario, partners, items. The game changes the speed after every second tick only and stands still for one picture at the top.
namespace {
constexpr uint32_t kJumpSpeed = 4, kJumpFaster = 8, kJumpMore = 12, kJumpMost = 16;
void begin_fall(uint32_t jump, uint32_t kind) {
    for (uint32_t i = 0; i < 20; i += 4) st32(jump + kJumpSpeed + i, ld32(kind + 20 + i));
    st8(jump, 1);
}
double jump_way(uint32_t jump, bool stays, float ticks) {
    const uint32_t kind = ld32(jump + kJumpKind);
    if (!kind) return 0;
    auto now = [&](uint32_t at) { return (float)ldf32(jump + at); };
    float way = 0;
    for (float left = ticks; left > 0; left -= 1) {
        const uint32_t n = ld32(jump + kJumpTicks) + 1;
        st32(jump + kJumpTicks, n);
        if (n & 1) {
            const float more = now(kJumpMore) + now(kJumpMost), faster = now(kJumpFaster) + more;
            stf32(jump + kJumpMore, more), stf32(jump + kJumpFaster, faster), stf32(jump + kJumpSpeed, now(kJumpSpeed) + faster);
        }
        way += now(kJumpSpeed);
    }
    const float steps = ticks * 0.5f;
    if (ld8(jump)) return std::max(way, (float)ldf32(kind + 48) * steps);
    way = std::min(way, (float)ldf32(kind + 44) * steps);
    if (stays) return 0;
    if (way >= 0) return way;
    begin_fall(jump, kind);
    return 0;
}
}
HLE(paintsplash, NativeRateJump) {
    const uint32_t jump = c->r[3];
    cr_set_s(c, 0, !splits(), 0);
    if (!splits()) return;
    const float ticks = (float)(ldf32(ld32(kTimer) + 136) * g_parts / g_step);
    const double way = in_halves(jump, [&] { return jump_way(jump, c->r[4], ticks); }, [&] { return ld32(jump + kJumpTicks) << 1 | ld8(jump); });
    c->f[1].ps0 = c->f[1].ps1 = (float)(c->f[1].ps0 + way);
}

// Mario under a ceiling: asked when the whole step ends, for its whole way. Before the move the game keeps how far he wants to go; it is compared with limits for a step (fast or slow against
// the ceiling, up into an enemy), so that is always the way of a whole step.
HLE(paintsplash, NativeRateMarioWay) {
    const uint32_t mario = c->r[3], way = mario + 2480;
    stf32(way + 8, (float)c->f[0].ps0);
    if (!splits()) return;
    const bool kept = kept_whole(mario);
    const double gone = kept ? ldf32(mario + kPlace + 4) - std::bit_cast<float>(g_whole.last[1]) : ldf32(way + 4);
    stf32(way + 4, (float)(gone / steps_gone(kept)));
}
HLE(paintsplash, NativeRateRise) {
    double rise = c->f[30].ps0 - c->f[1].ps0;
    if (splits()) {
        const bool kept = kept_whole(c->r[31]);
        rise = half_step() ? c->f[31].ps0 : (kept ? c->f[30].ps0 - std::bit_cast<float>(g_whole.last[1]) : rise) / steps_gone(kept);
    }
    c->f[12].ps0 = c->f[12].ps1 = (float)rise;
}

HLE(paintsplash, NativeRateLetters) {
    constexpr uint32_t kWaits = 0, kWrites = 2;
    const uint32_t doing = c->r[12];
    c->r[12] = (doing == kWrites && each() != 1.0f && !g_rounds ? kWaits : doing) << 2;
}

// A time that is over in the middle of a step stays just short of its end until the step is whole.
namespace {
constexpr double kShort = 1.0 / 1024;
double until(double time, double end) { return whole() ? time : std::min(time, end - kShort); }
}

// A value that goes a share of the way to its target in every whole step: every picture goes from where the whole step began to the target of now.
namespace {
double smooth(uint32_t at, double now, double gap, double share) {
    if (!splits()) return gap * share + now;
    std::lock_guard lock(g_lock);
    Smooth& s = g_smooths[at];
    const bool next = s.picture + 1 == g_picture, half = next && g_mid && s.left == now;
    const double to = now + gap, last = next ? s.to : to;
    double value = half ? s.from : now;
    const int ticks = g_done + g_step;
    for (int end = g_parts; end <= ticks; end += g_parts) value += (last + (to - last) * std::min(1.0, double(end - g_done) / g_step) - value) * share;
    s.from = value;
    if (const int rem = ticks % g_parts) {
        const double rest = 1.0 - share;
        const double k = rest <= 0.0 ? 1.0 : rem * 2 == g_parts ? 1.0 - std::sqrt(rest) : 1.0 - std::pow(rest, (double)rem / g_parts);
        value += (to - value) * k;
    }
    s.picture = g_picture;
    s.to = to;
    return s.left = (float)value;
}
}
namespace {
double field_step() { return ldf32(ld32(kTimer) + 136) * g_parts / g_step; }
// Whether a value is so near its target that the game puts it there: for open sub-steps after the first, that is asked where the whole step began.
double gap_of_step(uint32_t at, double now, double gap, double limit) {
    if (!splits()) return gap;
    std::lock_guard lock(g_lock);
    Smooth& s = g_smooths[at];
    if (kept_from_half(s.picture) && s.left == now) return now + gap - s.from;
    if (!g_open && !g_mid && std::fabs(gap) < limit) s = {g_picture, now, (float)(now + gap), now + gap};
    return gap;
}
}
// The game counts degrees on past 180, or back, so that the target is always the short way round: what is kept follows.
namespace {
void same_turn(uint32_t at, double now, double target) {
    if (!splits()) return;
    std::lock_guard lock(g_lock);
    Smooth& s = g_smooths[at];
    const double turned = 360 * std::round((now - s.left) / 360);
    if (turned != 0 && now == (float)(s.left + turned)) s.left = now, s.from += turned, s.to += turned;
    s.to += 360 * std::round((target - s.to) / 360);
}
}
HLE(paintsplash, NativeRateRideNear) {
    const uint32_t at = c->r[30] + 48;
    const double now = ldf32(at), gap = c->f[11].ps0;
    same_turn(at, now, now + gap);
    if (splits()) c->f[21].ps0 = c->f[21].ps1 = std::fabs(gap_of_step(at, now, gap, c->f[9].ps0));
    cr_set_f(c, 0, c->f[21].ps0, c->f[9].ps0);
}
#define NATIVE_RATE_SMOOTH_STEP(to, gap, share, now, base, offset)                                 \
    HLE(paintsplash, NativeRateSmoothStep_##to##_##gap##_##share##_##now##_##base##_##offset) {   \
        c->f[to].ps0 = c->f[to].ps1 = (float)smooth(c->r[base] + offset, c->f[now].ps0, c->f[gap].ps0, c->f[share].ps0 * (splits() ? (double)g_parts / g_step : 1)); \
    }
// Spilt paint grows as far as its outermost drop. When the drop is gone at the end of a step, the paint has not grown in the pictures before either.
HLE(paintsplash, NativeRatePaintSpreads) {
    const uint32_t at = c->r[3] + 16;
    c->f[9].ps0 = c->f[9].ps1 = ldf32(c->r[3] + 28);
    std::lock_guard lock(g_lock);
    const auto s = g_smooths.find(at);
    if (s != g_smooths.end() && kept_from_half(s->second.picture) && s->second.left == ldf32(at)) stf32(at, (float)s->second.from);
}
#define NATIVE_RATE_NEAR(abs, limit, gap, base, offset)                                            \
    HLE(paintsplash, NativeRateNear_##abs##_##limit##_##gap##_##base##_##offset) {                \
        if (splits()) c->f[abs].ps0 = c->f[abs].ps1 = std::fabs(gap_of_step(c->r[base] + offset, ldf32(c->r[base] + offset), c->f[gap].ps0, c->f[limit].ps0)); \
        cr_set_f(c, 0, c->f[abs].ps0, c->f[limit].ps0);                                       \
    }
#define NATIVE_RATE_SLIDES(to, now, gap, base, offset)                                             \
    HLE(paintsplash, NativeRateSlides_##to##_##now##_##gap##_##base##_##offset) {                 \
        const double native = c->f[now].ps0 + c->f[to == 7 ? 0 : 11].ps0;                     \
        c->f[to].ps0 = c->f[to].ps1 = (float)(splits() ? smooth(c->r[base] + offset, c->f[now].ps0, c->f[gap].ps0, 0.25) : native); \
    }
NATIVE_RATE_SMOOTH_STEP(11, 9, 10, 12, 30, 36)
NATIVE_RATE_SMOOTH_STEP(12, 11, 8, 6, 30, 48)
NATIVE_RATE_SMOOTH_STEP(0, 9, 10, 0, 29, 72)
NATIVE_RATE_SMOOTH_STEP(11, 8, 10, 7, 3, 16)
NATIVE_RATE_SMOOTH_STEP(12, 9, 11, 12, 3, 36)
NATIVE_RATE_SMOOTH_STEP(9, 10, 11, 9, 9, 32)
NATIVE_RATE_SMOOTH_STEP(13, 12, 7, 13, 11, 36)
NATIVE_RATE_SMOOTH_STEP(30, 0, 9, 1, 29, 84)
NATIVE_RATE_NEAR(10, 0, 8, 3, 16)
NATIVE_RATE_NEAR(10, 0, 9, 3, 36)
NATIVE_RATE_NEAR(12, 0, 8, 9, 32)
NATIVE_RATE_NEAR(12, 0, 8, 11, 36)
NATIVE_RATE_SLIDES(7, 12, 7, 28, 0)
NATIVE_RATE_SLIDES(13, 8, 9, 28, 4)
// The neck of the dragon that Mario rides turns with a share of a curve that runs for two seconds, begun again in every picture.
HLE(paintsplash, NativeRateTwist) {
    const uint32_t at = c->r[30] + 12;
    if (splits()) {
        const double now = ldf32(at), rest = 1 - (field_step() + 0.1) / 120;
        c->f[1].ps0 = c->f[1].ps1 = (float)smooth(at, now, ldf32(at + 4) - now, 1 - rest * rest);
    }
    stf32(at, (float)c->f[1].ps0);
}

// The ride is pushed away from walls once in a whole step, from where it is at the end of it. Until then every picture shows its share of the push; the last one takes that back and pushes from its own place.
namespace {
struct PushHalf {
    uint32_t figure = 0, picture = 0;
    double x = 0, z = 0;
    float kept_x = 0, kept_z = 0, shown_x = 0, shown_z = 0;  // the place without what only shows a part of a whole step, and with it
} g_from_walls;
// The share of the push that this picture gives, and how much of it only shows a part of a whole step.
void from_walls(Cpu* c, double x, double z, double share) {
    const int ticks = g_done + g_step, wholes = ticks / g_parts, rem = ticks % g_parts;
    const double left = splits() ? int_pow(1 - share, wholes) : 1 - share, shown = splits() && rem ? left * share * rem / g_parts : 0;
    PushHalf& p = g_from_walls;
    const uint32_t place = c->r[31] + kPlace;
    if (p.figure != c->r[31] || p.picture != g_picture) p = {c->r[31], g_picture, 0, 0, (float)ldf32(place), (float)ldf32(place + 8)};
    p.x += x * shown, p.z += z * shown;
    p.kept_x = (float)(p.kept_x + x * (1 - left)), p.kept_z = (float)(p.kept_z + z * (1 - left));
    x *= 1 - left + shown, z *= 1 - left + shown;
    p.shown_x = (float)(ldf32(place) + x), p.shown_z = (float)(ldf32(place + 8) + z);
    c->f[1].ps0 = c->f[1].ps1 = c->f[11].ps0 = c->f[11].ps1 = p.shown_x;
    c->f[31].ps0 = c->f[31].ps1 = p.shown_z;
}
}
HLE(paintsplash, NativeRateFromWallsBack) {
    c->r[3] = c->r[30];
    const uint32_t figure = c->r[31];
    PushHalf& p = g_from_walls;
    if (p.figure != figure || !kept_from_half(p.picture) || (p.x == 0 && p.z == 0)) return;
    const float x = ldf32(figure + kPlaceX), z = ldf32(figure + kPlaceZ);
    stf32(figure + kPlaceX, x == p.shown_x ? p.kept_x : (float)(x - p.x)), stf32(figure + kPlaceZ, z == p.shown_z ? p.kept_z : (float)(z - p.z));
    st8(figure + 1354, 1), st32(figure + 1316, ld32(figure + 1316) & ~8u);  // as the game marks a figure that has moved
    if (!ld8(figure + 1364)) st32(figure + 1360, ld32(figure + 1360) | 5);
}
HLE(paintsplash, NativeRateFromWallsAll) {
    if (splits()) from_walls(c, c->f[11].ps0 - c->f[1].ps0, c->f[9].ps0 - c->f[31].ps0, 1);
    else c->f[31].ps0 = c->f[31].ps1 = c->f[9].ps0;
}
HLE(paintsplash, NativeRateFromWalls) {
    if (splits()) from_walls(c, c->f[12].ps0, c->f[11].ps0, c->f[10].ps0);
    else c->f[31].ps0 = c->f[31].ps1 = (float)std::fma(c->f[11].ps0, c->f[10].ps0, c->f[31].ps0);
}
// Paint in slow motion: how fast it goes is asked at the end of the whole step, also in the pictures before.
namespace {
void slow_paint(Cpu* c, double speed) {
    double ticks = c->f[28].ps0 * speed;
    if (splits()) {
        const double left = ldf32(c->r[29] + 2960) + c->f[28].ps0, least = ldf32(release::Data{0x100B5894}), all = ldf32(release::Data{0x100B5898}), ramp = ldf32(release::Data{0x100B58A0});
        const double tick = c->f[28].ps0 / g_step;
        ticks = 0;
        for (int i = 1; i <= g_step; i++) {
            const int end_i = i + (g_parts - 1 - ((g_done + i - 1) % g_parts));
            const double then = left - tick * end_i;
            const double share = ramp <= 0 ? 1 : then > 0 ? 1 - std::clamp((all - then) / ramp, 0.0, 1.0) : std::min(-then / ramp, 1.0);
            ticks += tick * (least + (1 - least) * share);
        }
    }
    c->f[28].ps0 = c->f[28].ps1 = (float)ticks;
}
}
HLE(paintsplash, NativeRateSlowPaint_7) { slow_paint(c, c->f[7].ps0); }
HLE(paintsplash, NativeRateSlowPaint_13) { slow_paint(c, c->f[13].ps0); }
HLE(paintsplash, NativeRateShoveKept) {
    const double left = c->f[11].ps0, kept = c->f[0].ps0;
    c->f[11].ps0 = c->f[11].ps1 = (float)(splits() ? smooth(c->r[31] + 2460, left, -left, 1 - kept) : left * kept);
}
// The camera of the parts seen from the side comes 1/8 nearer in every picture.
HLE(paintsplash, NativeRateSideCameraComes) {
    constexpr double kShare = 0.125;
    const uint32_t made = c->r[1] + 32, at = c->r[3] + 96;
    for (uint32_t i = 0; splits() && i < 12; i += 4) {
        const double now = ldf32(at + i);
        stf32(made + i, (float)smooth(at + i, now, (ldf32(made + i) - now) / kShare, kShare));
    }
    st32(at, ld32(made));
}
HLE(paintsplash, NativeRateFollows) {
    const uint32_t figure = c->r[3] = c->r[31], z = c->r[1] + 16;
    const double used = 0.125 * c->f[31].ps0, share = used * g_parts / g_step;
    if (!splits() || used <= 0) return;
    const double x = c->f[10].ps0, y = c->f[10].ps1, deep = ldf32(figure + kPlaceZ);
    c->f[9].ps0 = (float)smooth(figure + kPlaceX, x, (c->f[9].ps0 - x) / used, share);
    c->f[9].ps1 = (float)smooth(figure + kPlaceX + 4, y, (c->f[9].ps1 - y) / used, share);
    stf32(z, (float)smooth(figure + kPlaceZ, deep, (ldf32(z) - deep) / used, share));
}
HLE(paintsplash, NativeRateIsThere_9_11) { cr_set_f(c, 0, whole() ? c->f[9].ps0 : std::max(c->f[9].ps0, c->f[11].ps0), c->f[11].ps0); }
HLE(paintsplash, NativeRateLeftToZero_9_12_25) {
    const double left = (float)(c->f[12].ps0 - c->f[25].ps0);
    c->f[9].ps0 = c->f[9].ps1 = whole() ? left : std::max(left, 0.0);
}
HLE(paintsplash, NativeRateWholeStepHalf_29_12_0) { c->f[29].ps0 = c->f[29].ps1 = (float)(c->f[12].ps0 * c->f[0].ps0 * (splits() ? (double)g_parts / g_step : 1)); }

// Mario slides down a slope: the speed grows to a limit, the way is the one of the whole step.
namespace {
float g_pull = 0;
struct Slope {
    uint32_t at = 0, picture = 0;
    float before = 0, after = 0;
} g_slope;
}
// Whether the slide ends is decided by the speed the whole step begins with.
HLE(paintsplash, NativeRateSlopeSpeed) {
    const uint32_t at = c->r[26];
    const float speed = ldf32(at);
    const bool kept = kept_from_half(g_slope.picture) && g_slope.at == at && g_slope.after == speed;
    if (kept && g_open) g_slope.picture = g_picture;
    c->f[11].ps0 = c->f[11].ps1 = kept ? g_slope.before : speed;
}
HLE(paintsplash, NativeRateSlopePull) {
    g_pull = (float)c->f[26].ps0;
    cr_set_f(c, 0, c->f[26].ps0, c->f[31].ps0);
}
HLE(paintsplash, NativeRateSlopeWay) {
    const uint32_t at = c->r[26];
    if (!splits() || c->f[28].ps0 <= 0) return stf32(at, (float)c->f[11].ps0);
    const float ticks = (float)field_step(), most = ldf32(c->r[1] + 32), least = ldf32(c->r[1] + 36);
    const double way = in_halves(at, [&]() -> double {
        const float speed = ldf32(at);
        float pull = g_pull, after = (float)((double)pull * ticks + speed);
        if ((pull > 0 && after > most) || (pull < 0 && after < least)) {
            pull = ((pull > 0 ? most : least) - speed) / ticks;
            after = (float)((double)pull * ticks + speed);
        }
        after = pull > 0 ? std::min(after, most) : std::max(after, least);
        stf32(at, after);
        g_slope = {at, g_picture, speed, after};
        return (float)((double)speed * ticks + 0.5f * pull * ticks * ticks);
    }, [&] { return ld32(at); });
    c->f[11].ps0 = c->f[11].ps1 = ldf32(at);
    c->f[24].ps0 = c->f[24].ps1 = (float)way;
}

// Mario's height gives way when he goes up or down: by the way of the whole step, between two limits, then back towards his own height.
namespace {
struct Stretch {
    uint32_t table = 0, picture = 0;
    double now = 0, way = 0, from = 0, half_way = 0;
    float left = 0;
} g_stretch;
}
HLE(paintsplash, NativeRateStretchBegin) {
    g_stretch.table = c->r[3];
    g_stretch.way = 0;
    c->r[9] = ld8(c->r[3] + 40);
}
HLE(paintsplash, NativeRateStretchNow) { g_stretch.now = c->f[30].ps0 = c->f[30].ps1 = c->f[1].ps0; }
HLE(paintsplash, NativeRateStretchWay) {
    g_stretch.way = c->f[26].ps0;
    c->f[9].ps0 = c->f[9].ps1 = (float)(c->f[8].ps0 - c->f[26].ps0);
}
HLE(paintsplash, NativeRateStretch) {
    c->f[1].ps0 = c->f[1].ps1 = c->f[30].ps0;
    if (!splits()) return;
    constexpr double kLow = 0.9f, kHigh = 1.1f;
    Stretch& s = g_stretch;
    const double height = ldf32(s.table + 44), back = ldf32(s.table + 48) * field_step(), tick = s.way / g_step;
    auto step = [&](double from, double way) {
        if (way != 0) from = std::clamp(from - way / height, kLow, kHigh);
        return std::fabs(1 - from) <= back ? 1 : from < 1 ? from + back : from - back;
    };
    const bool half = kept_from_half(s.picture) && s.left == (float)s.now;
    double value = half ? s.from : s.now, acc = g_mid && half ? s.half_way : 0;
    const int ticks = g_done + g_step;
    for (int end = g_parts; end <= ticks; end += g_parts) {
        const int take = end == g_parts ? g_parts - g_done : g_parts;
        value = step(value, acc + take * tick);
        acc = 0;
    }
    s.from = value;
    if (const int rem = ticks % g_parts) {
        const double open_way = acc + std::min(rem, g_step) * tick;
        value += (step(value, open_way * g_parts / rem) - value) * rem / g_parts;
        s.half_way = open_way;
    } else {
        s.half_way = 0;
    }
    s.picture = g_picture;
    c->f[1].ps0 = c->f[1].ps1 = s.left = (float)value;
}

namespace {
struct Span {
    enum Kind { kKept, kShown, kTurned, kAtEnd };  // kTurned: degrees, the short way round; kAtEnd: changes only when the whole step is over
    uint32_t at, words;
    Kind kind;
    bool operator==(const Span&) const = default;
};
struct Place3 {
    double x = 0, y = 0, z = 0;
    bool operator==(const Place3&) const = default;
};
Place3 place_at(uint32_t at) { return {ldf32(at), ldf32(at + 4), ldf32(at + 8)}; }
void put_place(uint32_t at, const Place3& p) { stf32(at, (float)p.x), stf32(at + 4, (float)p.y), stf32(at + 8, (float)p.z); }
struct Halfway {
    uint32_t picture = 0;
    bool open = false;
    std::vector<Span> spans;
    std::vector<uint32_t> from, left;
    Place3 begin, before;  // the cameras: where Mario was at the beginning of this whole step and of the one before, or the target in the picture before
    Place3 last;           // the camera behind Mario: where he was before the last picture
    double ran = 0;        // and the share of the open whole step that has run
    int skipped = 0;       // the parts of the open whole step that passed in a pause
    bool runs = false;     // a thread is inside this part now
};
Kept<Halfway> g_halfway;
// The game fills figures with paint on several threads at once: each has its own.
struct Running {
    bool on = false, lends = false;
    int end = 0;  // the tick of this picture at which the whole step that runs now is over
    std::vector<Span> spans;
    Halfway* half = nullptr;
    uint32_t places[9];
    Place3 target;
    uint32_t object = 0, count = 0;
    double step = 0;
    int skips = 0;  // ticks of this picture before the first whole step that runs
};
thread_local Running g_run;

template <class Each> void each_word(const std::vector<Span>& spans, Each each) {
    size_t i = 0;
    for (const Span& s : spans)
        for (uint32_t k = 0; k < s.words; k++) each(s.at + 4 * k, i++, s.kind);
}
std::vector<uint32_t> words(const std::vector<Span>& spans) {
    std::vector<uint32_t> out;
    each_word(spans, [&](uint32_t at, size_t, Span::Kind) { out.push_back(ld32(at)); });
    return out;
}
float as_float(uint32_t v) {
    float f;
    memcpy(&f, &v, sizeof f);
    return f;
}
// Where something will be at the end of the whole step that runs now, when it goes on as in this picture.
Place3 at_end(const Place3& last, const Place3& now) {
    if (g_run.end == g_step) return now;
    auto then = [](double a, double b) { return a + (b - a) * g_run.end / g_step; };
    return {then(last.x, now.x), then(last.y, now.y), then(last.z, now.z)};
}
Place3 behind(const Place3& now, const Place3& begin, double k) { return {now.x - (now.x - begin.x) * k, now.y - (now.y - begin.y) * k, now.z - (now.z - begin.z) * k}; }
// lends: what runs inside reads the time of a step from the game's timer. Not for a part that several threads run at once, as all read the same timer.
bool section_begins(uint32_t object, std::vector<Span> spans, bool lends = true) {
    if (!g_run.on) {
        if (!splits()) return false;
        std::lock_guard lock(g_lock);
        if (g_halfway.size() > kMostKept) std::erase_if(g_halfway, [](const auto& h) { return !h.second.runs && h.second.picture + 1 < g_picture; });
        Halfway& h = g_halfway[object];
        h.runs = true;
        g_run.on = true;
        g_run.end = g_parts - g_done;
        g_run.half = &h;
        if (const int skips = std::exchange(g_run.skips, 0)) g_run.end = skips + g_parts, h.open = false;
        if (!h.open || !kept_from_half(h.picture)) h.skipped = 0;
        else if (h.spans == spans)
            each_word(spans, [&](uint32_t at, size_t i, Span::Kind) {
                if (ld32(at) == h.left[i]) st32(at, h.from[i]);
            });
        g_run.end += h.skipped;
    }
    g_run.spans = std::move(spans);
    g_run.half->from = words(g_run.spans);
    if (g_run.lends = lends) lend_steps(times(g_parts));
    return true;
}
// Says whether one more whole step begins in this picture.
bool section_ends(Cpu* c, bool* half_way = nullptr) {
    bool more = false;
    if (g_run.on) {
        if (g_run.lends) take_steps_back();
        Halfway& h = *g_run.half;
        h.open = g_run.end > g_step;
        if (!h.open) more = (g_run.end += g_parts) <= g_step + g_parts - 1;
        if (!more) {
            std::lock_guard lock(g_lock);
            g_run.on = h.runs = false;
            h.picture = g_picture;
        }
        if (h.open) {
            const double frac = double(g_parts - (g_run.end - g_step)) / g_parts;
            each_word(g_run.spans, [&](uint32_t at, size_t i, Span::Kind kind) {
                if (kind == Span::kKept) return;
                if (kind == Span::kAtEnd) return st32(at, h.from[i]);
                const double from = as_float(h.from[i]);
                double way = ldf32(at) - from;
                if (kind == Span::kTurned) way = std::remainder(way, 360.0);
                stf32(at, (float)(from + way * frac));
            });
            h.left = words(g_run.spans);
            h.spans = g_run.spans;
        }
        if (half_way) *half_way = h.open;
    }
    cr_set_s(c, 0, more, 0);
    return more;
}
}

// The panel of a card in battle runs to its place in a number of steps.
HLE(paintsplash, NativeRatePanelBegin) { section_begins(c->r[31], {{c->r[31] + 716, 3, Span::kShown}, {c->r[31] + 740, 1, Span::kKept}, {c->r[31] + 768, 1, Span::kShown}}); }
HLE(paintsplash, NativeRatePanelEnd) {
    bool half = false;
    section_ends(c, &half);
    if (!half) return;
    auto part = [&](uint32_t whole) { return (ldf32(c->r[31] + whole) - ldf32(c->r[31] + 768)) / 100; };
    c->f[26].ps0 = c->f[26].ps1 = (float)part(688);
    c->f[25].ps0 = c->f[25].ps1 = (float)std::max(part(680), 0.0);
    c->f[27].ps0 = c->f[27].ps1 = (float)part(684);
}

// The camera of the battle goes a share of the way in every tick and puts itself into the scene each time.
HLE(paintsplash, NativeRateBattleCameraBegin) {
    constexpr uint32_t kTrembles = 28, kSways = 32, kPlaceNow = 152, kTurnNow = 164, kLensNow = 176, kWay = 256, kFades = 404;
    const uint32_t camera = c->r[31];
    if (!g_run.on && (!g_on || ldf32(ld32(kTimer) + 136) <= 0)) return;
    std::vector<Span> spans{{camera + kPlaceNow, 3, Span::kShown}, {camera + kTurnNow, 3, Span::kTurned}, {camera + kLensNow, 4, Span::kShown}, {camera + kWay, 4, Span::kKept}, {camera + kFades, 1, Span::kKept}};
    if (const uint32_t how = ld32(camera + kTrembles); how != 3 && how != 4) spans.push_back({camera + kSways, 1, Span::kKept});
    if (!section_begins(camera, std::move(spans))) return;
    g_still = g_run.end < g_parts;
    c->f[27].ps0 = c->f[27].ps1 = 360, c->f[28].ps0 = c->f[28].ps1 = 0;
    c->f[30].ps0 = c->f[30].ps1 = 1, c->f[31].ps0 = c->f[31].ps1 = 180;
}
HLE(paintsplash, NativeRateBattleCameraEnd) {
    const uint32_t now = c->r[28];
    bool half = false;
    g_still = false;
    if (section_ends(c, &half) || !half) return;
    auto set = [&](int reg, float value) { c->f[reg].ps0 = c->f[reg].ps1 = value; };
    set(14, ldf32(now + 44)), set(15, ldf32(now + 48)), set(19, ldf32(now + 40));
    set(16, 1), set(21, 0), set(23, 1);
    cr_set_s(c, 0, -1, 0);
}

// The bait that hangs before the dragon swings, and its shadow follows 31 steps later.
// A late picture may end the whole step in which its time ends and begin the one in which it swings.
HLE(paintsplash, NativeRateBaitWaits) {
    bool swings = false;
    if (splits() && c->f[12].ps0 >= 0) {
        const double tick = c->f[25].ps0 / g_step;
        for (int over = g_parts - g_done; over < g_step && !swings; over += g_parts)
            if (const float left = (float)(c->f[12].ps0 - tick * over); left < 0) {
                stf32(c->r[31] + 112, left);
                g_run.skips = over;
                swings = true;
            }
    }
    cr_set_s(c, 0, swings, 0);
}
HLE(paintsplash, NativeRateBaitBegin) {
    const uint32_t bait = c->r[31];
    std::vector<Span> spans{{bait + 84, 1, Span::kTurned}, {bait + 92, 1, Span::kTurned}, {bait + 104, 2, Span::kKept}, {bait + 116, 65, Span::kKept}};
    for (uint32_t joint : {72, 76, 80}) spans.push_back({ld32(ld32(bait + joint) + 108) + 32, 3, Span::kTurned});
    if (section_begins(bait, std::move(spans))) c->f[25].ps0 = c->f[25].ps1 = ldf32(ld32(kTimer) + 136);
}
HLE(paintsplash, NativeRateBaitEnd) {
    section_ends(c);
    if (!splits()) return;
    for (uint32_t joint : {72, 76, 80}) st8(ld32(ld32(ld32(c->r[31] + joint) + 108) + 16), 1);
}

// The camera follows a place near Mario with a share of the way in every picture, and gives way when he walks faster than in the picture before.
HLE(paintsplash, NativeRateCameraBegin) {
    constexpr uint32_t kLeash = 2844, kFollows = 2440 + 364;
    const uint32_t mario = c->r[30];
    const bool first = !g_run.on;
    if (!section_begins(mario, {{mario + kLeash, 2, Span::kShown}, {mario + kFollows, 9, Span::kShown}})) return;
    Halfway& h = *g_run.half;
    if (first) {
        for (uint32_t i = 0; i < 9; i++) g_run.places[i] = ld32(mario + kPlace + 4 * i);
        if (h.picture + 1 != g_picture) {
            // When Mario goes on after a pause, the rest of a whole step alone is a part of a step, as the pause may have left the beginning of one alone.
            const Place3 last = place_at(mario + kLastPlace), before = place_at(mario + kPlaceBefore);
            const bool cut = h.open && h.last == before, goes_on = cut || h.begin == last;
            if (cut) h.before = behind(last, h.begin, 1 / h.ran);
            if (!goes_on) h.before = before;
            if (goes_on && g_mid && g_done + g_step <= g_parts) h.skipped = g_done, g_run.end = g_parts;
            h.begin = last;
        }
    }
    for (uint32_t i = 0; i < 9; i++) st32(mario + kPlace + 4 * i, g_run.places[i]);
    const Place3 now = place_at(mario + kPlace), last = place_at(mario + kLastPlace), end = at_end(last, now);
    put_place(mario + kPlace, end), put_place(mario + kLastPlace, h.begin), put_place(mario + kPlaceBefore, h.before);
    h.last = g_run.end < g_parts ? last : h.begin;
    h.ran = double(g_parts - (g_run.end - g_step)) / g_parts;
    if (g_run.end <= g_step) h.before = h.begin, h.begin = end;
    else if (!g_open) h.before = behind(now, h.begin, 1 / h.ran), h.begin = now;
}
HLE(paintsplash, NativeRateCameraEnd) {
    const uint32_t mario = c->r[30];
    const bool ran = g_run.on;
    if (section_ends(c) || !ran) return;
    for (uint32_t i = 0; i < 9; i++) st32(mario + kPlace + 4 * i, g_run.places[i]);
}

HLE(paintsplash, NativeRateSideCameraBegin) {
    const uint32_t target = c->r[1] + 8;
    if (!g_run.on) g_run.object = c->r[3], g_run.target = place_at(target);
    c->r[3] = g_run.object;
    if (!section_begins(c->r[30], {{c->r[30], 1, Span::kKept}, {c->r[3] + 12, 3, Span::kShown}})) return;
    const Halfway& h = *g_run.half;
    put_place(target, h.picture + 1 == g_picture ? at_end(h.begin, g_run.target) : g_run.target);
}
HLE(paintsplash, NativeRateSideCameraEnd) {
    const bool ran = g_run.on;
    const uint32_t place = c->r[1] + 8, camera = c->r[3] + 12;
    if (ran) put_place(camera, place_at(place));
    if (section_ends(c) || !ran) return;
    put_place(place, place_at(camera));
    g_run.half->begin = g_run.target;
}

// Paint that fills a cutout or a card, faster and faster.
HLE(paintsplash, NativeRateFillsBegin) {
    if (section_begins(c->r[30], {{c->r[30] + 360, 1, Span::kShown}, {c->r[30] + 380, 1, Span::kAtEnd}, {c->r[30] + 384, 1, Span::kShown}}, false)) c->f[30].ps0 = c->f[30].ps1 = (float)(ldf32(ld32(kTimer) + 88) * times(g_parts));
}
HLE(paintsplash, NativeRateFillsEnd) {
    if (!section_ends(c) && splits()) c->f[30].ps0 = c->f[30].ps1 = ldf32(ld32(kTimer) + 88);
}

HLE(paintsplash, NativeRateInkDropBegin) {
    if (!g_run.on) g_run.count = c->r[31], g_run.step = c->f[29].ps0;
    c->r[31] = g_run.count;
    c->r[12] = ld32(c->r[29] + 752);  // a step before this one has used the register
    std::vector<Span> spans;
    for (uint32_t i = 0; i < g_run.count; i++) spans.push_back({ld32(c->r[29] + 752) + 44 * i, 6, Span::kShown});
    if (section_begins(c->r[29], std::move(spans))) c->f[29].ps0 = c->f[29].ps1 = (float)(g_run.step * g_parts / g_step);
}
HLE(paintsplash, NativeRateInkDropEnd) { section_ends(c); }

HLE(paintsplash, NativeRateNearlyThere) {
    const uint32_t at = c->r[31] + 4108;
    double gap = c->f[11].ps0;
    if (splits()) {
        std::lock_guard lock(g_lock);
        const auto s = g_smooths.find(at);
        if (s != g_smooths.end() && kept_from_half(s->second.picture) && s->second.left == ldf32(at)) {
            const double d = c->f[31].ps0 - s->second.from;
            gap = d * d;
        }
    }
    cr_set_f(c, 0, gap, c->f[12].ps0);
}

#define NATIVE_RATE_UNTIL(time, end)                                                               \
    HLE(paintsplash, NativeRateUntil_##time##_##end) {                                            \
        const double a = until(c->f[time].ps0, c->f[end].ps0);                                \
        if (a != c->f[time].ps0) c->f[time].ps0 = c->f[time].ps1 = (float)a;                  \
        cr_set_f(c, 0, c->f[time].ps0, c->f[end].ps0);                                        \
    }
#define NATIVE_RATE_PAST(time, end)                                                                \
    HLE(paintsplash, NativeRatePast_##time##_##end) {                                             \
        if (!whole()) c->f[time].ps0 = c->f[time].ps1 = std::max(c->f[time].ps0, c->f[end].ps0); \
        cr_set_f(c, 0, c->f[time].ps0, c->f[end].ps0);                                        \
    }
#define NATIVE_RATE_LEFT(to, now, one)                                                             \
    HLE(paintsplash, NativeRateLeft_##to##_##now##_##one) {                                       \
        const double now_left = c->f[now].ps0;                                                \
        double left = (float)(now_left - c->f[one].ps0);                                      \
        if (!whole() && now_left > 0) left = std::max(left, kShort);                          \
        c->f[to].ps0 = c->f[to].ps1 = left;                                                   \
    }
// Something that is over when the time is above or below the end. Until the step is whole it stays at the end.
#define NATIVE_RATE_NOT_OVER(end, time)                                                            \
    HLE(paintsplash, NativeRateNotOver_##end##_##time) {                                          \
        const bool over = c->f[time].ps0 >= c->f[end].ps0;                                    \
        if (whole() || !over) return cr_set_f(c, 0, c->f[end].ps0, c->f[time].ps0);           \
        c->f[time].ps0 = c->f[time].ps1 = c->f[end].ps0;                                      \
        cr_set_f(c, 0, 1, 0);                                                                 \
    }
#define NATIVE_RATE_NOT_UNDER(end, time)                                                           \
    HLE(paintsplash, NativeRateNotUnder_##end##_##time) {                                         \
        const bool under = c->f[time].ps0 <= c->f[end].ps0;                                   \
        if (whole() || !under) return cr_set_f(c, 0, c->f[end].ps0, c->f[time].ps0);          \
        c->f[time].ps0 = c->f[time].ps1 = c->f[end].ps0;                                      \
        cr_set_f(c, 0, 0, 1);                                                                 \
    }
#define NATIVE_RATE_UP_TO_ZERO(to, now, one)                                                       \
    HLE(paintsplash, NativeRateUpToZero_##to##_##now##_##one) {                                   \
        const float left = (float)(c->f[now].ps0 - c->f[one].ps0);                            \
        c->f[to].ps0 = c->f[to].ps1 = whole() ? left : std::max(left, 0.0f);                  \
    }
#define NATIVE_RATE_REACHED(count, end)                                                            \
    HLE(paintsplash, NativeRateReached_##count##_##end) {                                         \
        const int32_t a = (int32_t)c->r[count], b = (int32_t)c->r[end];                       \
        cr_set_s(c, 0, whole() ? a : std::min(a, b - 1), b);                                  \
    }
NATIVE_RATE_NOT_OVER(0, 12) NATIVE_RATE_NOT_OVER(4, 3) NATIVE_RATE_NOT_OVER(12, 31) NATIVE_RATE_NOT_UNDER(12, 31)
NATIVE_RATE_UP_TO_ZERO(12, 12, 13) NATIVE_RATE_UP_TO_ZERO(12, 13, 0) NATIVE_RATE_UP_TO_ZERO(11, 12, 13) NATIVE_RATE_UP_TO_ZERO(11, 12, 31)
NATIVE_RATE_REACHED(29, 10) NATIVE_RATE_REACHED(12, 0)
NATIVE_RATE_UNTIL(29, 1) NATIVE_RATE_UNTIL(30, 31) NATIVE_RATE_UNTIL(11, 9)
NATIVE_RATE_LEFT(9, 9, 28) NATIVE_RATE_LEFT(7, 12, 28)
// A value that goes to its end in a number of ticks: none means at once.
HLE(paintsplash, NativeRateUntil_9_12) {
    if (c->f[12].ps0 > 0) c->f[9].ps0 = c->f[9].ps1 = (float)until(c->f[9].ps0, c->f[12].ps0);
    cr_set_f(c, 0, c->f[9].ps0, c->f[12].ps0);
}
#define NATIVE_RATE_NOT_ABOVE(what, end)                                                           \
    HLE(paintsplash, NativeRateNotAbove_##what##_##end) {                                         \
        cr_set_f(c, 0, whole() ? c->f[what].ps0 : std::min(c->f[what].ps0, c->f[end].ps0), c->f[end].ps0); \
    }
NATIVE_RATE_NOT_ABOVE(3, 12) NATIVE_RATE_NOT_ABOVE(1, 0)
// What moves on from state to state and stays in some of them for one picture stays there for the whole step: what comes after a state that went on before the end of the step waits for the next one.
namespace {
constexpr uint32_t kNoState = 255;
struct State {
    uint32_t picture = 0, state = 0;
};
Kept<State> g_states;
bool rests(uint32_t at, uint32_t state) {
    if (!splits()) return false;
    std::lock_guard lock(g_lock);
    State& s = g_states[at];
    if (g_mid && g_done + g_step <= g_parts && kept_from_half(s.picture) && state > s.state) {
        if (g_open) s.picture = g_picture;
        return true;
    }
    if (half_step()) {
        if (!g_mid || !kept_from_half(s.picture)) s = {g_picture, state};
        else s.picture = g_picture;
    }
    return false;
}
}
#define NATIVE_RATE_STATE(to, base, offset)                                                        \
    HLE(paintsplash, NativeRateState_##to##_##base##_##offset) {                                  \
        const uint32_t at = c->r[base] + offset, state = ld32(at);                            \
        c->r[to] = rests(at, state) ? kNoState : state;                                       \
    }
#define NATIVE_RATE_STATE_IS(state, number, base, offset)                                          \
    HLE(paintsplash, NativeRateStateIs_##state##_##number##_##base##_##offset) {                  \
        if (rests(c->r[base] + offset, c->r[state])) c->r[state] = kNoState;                  \
        cr_set_s(c, 0, c->r[state], c->r[number]);                                            \
    }
NATIVE_RATE_STATE(0, 31, 16) NATIVE_RATE_STATE(8, 30, 4) NATIVE_RATE_STATE(9, 29, 120) NATIVE_RATE_STATE(12, 29, 8)
NATIVE_RATE_STATE_IS(0, 7, 31, 4) NATIVE_RATE_STATE_IS(6, 12, 30, 44) NATIVE_RATE_STATE_IS(12, 7, 29, 88)
HLE(paintsplash, NativeRateRests_30_16) { cr_set_s(c, 0, rests(c->r[30] + 16, ld32(c->r[30] + 16)), 0); }
HLE(paintsplash, NativeRateRests_29_4) {
    c->r[30] = 0;  // not over
    cr_set_s(c, 0, rests(c->r[29] + 4, ld32(c->r[29] + 4)), 0);
}
// A time whose state goes on in the picture it begins in runs until the whole step is over.
#define NATIVE_RATE_STILL_RUNS(state, base, time)                                                  \
    HLE(paintsplash, NativeRateStillRuns_##state##_##base##_##time) {                             \
        std::lock_guard lock(g_lock);                                                         \
        const auto v = g_visits.find(c->r[base] + time);                                      \
        const bool runs = g_done + g_step <= g_parts && v != g_visits.end() && kept_from_half(v->second.picture); \
        if (runs) c->r[state] = 0;                                                            \
        cr_set_s(c, 0, runs, 0);                                                              \
    }
NATIVE_RATE_STILL_RUNS(5, 29, 64) NATIVE_RATE_STILL_RUNS(6, 29, 64) NATIVE_RATE_STILL_RUNS(9, 30, 28)
// Times in milliseconds: a tick of them is no exact number, and what rounding leaves over decides whether a time that is a whole number of steps ends one step later.
// So the time at the end of a whole step is counted from the one at its beginning, as at Native 30, and the pictures before show their share.
namespace {
struct Ms {
    uint32_t picture = 0;
    float begin = 0, shown = 0;
};
Kept<Ms> g_ms;
float ms_begin(uint32_t at, float now) {
    const auto m = g_ms.find(at);
    return m != g_ms.end() && kept_from_half(m->second.picture) && m->second.shown == now ? m->second.begin : now;
}
float ms_after(uint32_t at, float now, double ticks, double ms, double end) {
    if (!splits()) return (float)std::fma(ticks, ms, now);
    std::lock_guard lock(g_lock);
    if (g_ms.size() > kMostKept) std::erase_if(g_ms, [](const auto& m) { return m.second.picture + 1 < g_picture; });
    const double step = ticks * g_parts / g_step;
    float begin = ms_begin(at, now);
    for (int i = 0; i < g_wholes; i++) begin = (float)std::fma(step, ms, begin);
    if (!g_open) return begin;
    double shown = begin + step * ms * ((g_done + g_step) % g_parts) / g_parts;
    if (ms < 0 && begin > end) shown = std::max(shown, end + kShort);
    if (ms > 0 && begin < end) shown = std::min(shown, end - kShort);
    g_ms[at] = {g_picture, begin, (float)shown};
    return (float)shown;
}
}
#define NATIVE_RATE_MS_LEFT(to, ticks, ms, now, base, offset)                                      \
    HLE(paintsplash, NativeRateMsLeft_##to##_##ticks##_##ms##_##now##_##base##_##offset) {        \
        c->f[to].ps0 = c->f[to].ps1 = ms_after(c->r[base] + offset, (float)c->f[now].ps0, c->f[ticks].ps0, -c->f[ms].ps0, 0); \
    }
#define NATIVE_RATE_MS_UP(to, ticks, ms, now, end, base, offset)                                   \
    HLE(paintsplash, NativeRateMsUp_##to##_##ticks##_##ms##_##now##_##end##_##base##_##offset) {  \
        c->f[to].ps0 = c->f[to].ps1 = ms_after(c->r[base] + offset, (float)c->f[now].ps0, c->f[ticks].ps0, c->f[ms].ps0, c->f[end].ps0); \
    }
NATIVE_RATE_MS_LEFT(13, 1, 9, 29, 28, 36) NATIVE_RATE_MS_LEFT(13, 1, 10, 29, 28, 36) NATIVE_RATE_MS_LEFT(13, 1, 11, 29, 28, 36) NATIVE_RATE_MS_LEFT(13, 1, 12, 29, 28, 36)
NATIVE_RATE_MS_LEFT(29, 1, 9, 29, 28, 40) NATIVE_RATE_MS_LEFT(29, 1, 10, 29, 28, 40)
NATIVE_RATE_MS_LEFT(29, 8, 7, 29, 31, 0) NATIVE_RATE_MS_LEFT(6, 1, 11, 28, 31, 524) NATIVE_RATE_MS_LEFT(12, 11, 13, 12, 3, 20)
NATIVE_RATE_MS_UP(3, 1, 7, 28, 4, 31, 552)
// The game counts this one tick by tick.
HLE(paintsplash, NativeRateFades_9_8_6_9) {
    static struct {
        uint32_t picture = 0, at = 0;
        float begin = 0, shown = 0;
        double ran = 0;
    } fade;
    const uint32_t at = c->r[31] + 404;
    const float now = (float)c->f[9].ps0;
    const double ms = c->f[8].ps0;
    if (!splits() || fade.at != at || fade.shown != now || fade.picture + 1 < g_picture) fade = {0, at, now, now, 0};
    for (fade.ran += c->f[6].ps0; fade.ran >= 1; fade.ran -= 1) fade.begin = (float)(fade.begin - ms);
    double left = fade.begin - ms * fade.ran;
    if (!whole() && now > 0) left = std::max(left, kShort);
    fade.picture = g_picture;
    c->f[9].ps0 = c->f[9].ps1 = fade.shown = (float)left;
}
// These two ask before they count. What counts is whether the time was over when the whole step began.
HLE(paintsplash, NativeRateWasUnderZero) {
    constexpr double kMs = 16.66666603088379;
    double begin = c->f[12].ps0;
    bool over = begin < c->f[0].ps0;
    if (splits()) {
        std::lock_guard lock(g_lock);
        begin = ms_begin(c->r[3] + 20, (float)begin);
        over = false;
        const double step = (double)ldf32(ld32(kTimer) + 88) * g_parts / g_step;
        for (int i = 0; i < g_wholes; i++, begin = (float)std::fma(-step, kMs, begin)) over |= begin < c->f[0].ps0;
    }
    cr_set_s(c, 0, over ? -1 : 1, 0);
}
// Asked at the start of a picture and counted later: the answer that the whole step began with is true for all of it.
#define NATIVE_RATE_BEGAN(time, end, base, offset)                                                 \
    HLE(paintsplash, NativeRateBegan_##time##_##end##_##base##_##offset) {                        \
        double now = c->f[time].ps0;                                                          \
        if (splits()) {                                                                       \
            std::lock_guard lock(g_lock);                                                     \
            Value& v = g_values[c->r[base] + offset];                                         \
            if (v.picture != g_picture) {                                                     \
                const int before = g_wholes ? g_step - (g_done + g_step) % g_parts : 0;       \
                const double answer = kept_from_half(v.picture) && v.before <= now ? v.before : now; \
                v = {g_picture, before ? now + (double)ldf32(ld32(kTimer) + 88) * before / g_step : answer, answer}; \
            }                                                                                 \
            now = v.now;                                                                      \
        }                                                                                     \
        cr_set_f(c, 0, now, c->f[end].ps0);                                                   \
    }
NATIVE_RATE_BEGAN(8, 28, 30, 604) NATIVE_RATE_BEGAN(11, 30, 30, 604)
// What falls below a mark is below it from the end of the whole step on.
HLE(paintsplash, NativeRateStaysAbove_29_30) {
    double now = c->f[29].ps0;
    if (!whole()) now += (double)ldf32(ld32(kTimer) + 88) / g_step * ((g_done + g_step) % g_parts);
    cr_set_f(c, 0, now, c->f[30].ps0);
}
HLE(paintsplash, NativeRateWasZero) {
    if (!splits()) return cr_set_f(c, 0, c->f[8].ps0, c->f[29].ps0);
    static uint32_t zero = 0;
    const bool is = c->f[8].ps0 == c->f[29].ps0;
    if (is && g_open && (!g_mid || g_wholes)) zero = g_picture;
    const bool over = is && whole() && (!g_mid || g_wholes > 1 || zero == g_began);
    cr_set_s(c, 0, over ? 0 : 1, 0);
}
// Something in the battle tilts in steps up to an end and may pass it by a part of a step: open sub-steps do the whole step again, from where it began.
namespace {
constexpr uint32_t kTilt = 360, kTiltMost = 364;
struct Tilt {
    uint32_t picture = 0;
    float from = 0, most_from = 0, now = 0;
};
Kept<Tilt> g_tilts;
template <class Goes> float tilt(uint32_t object, float now, double step, Goes goes) {
    if (!splits()) return (float)(now + step);
    const float most = ldf32(object + kTiltMost);
    std::lock_guard lock(g_lock);
    const int ticks = g_done + g_step;
    for (int end = g_parts; end <= ticks && goes(now); end += g_parts) now = (float)(now + step);
    if (const int rem = ticks % g_parts; rem && goes(now)) {
        const float from = now;
        now = (float)(now + step * rem / g_parts);
        g_tilts[object] = {g_picture, from, most, now};
    }
    return now;
}
// At the start of a whole step nothing is needed any more of what is kept from one of its parts to the next. In the middle of one it is.
void forget() {
    std::lock_guard lock(g_lock);
    auto clear = [](auto& kept) {
        if (kept.size() > kMostKept) kept.clear();
    };
    clear(g_halves), clear(g_visits), clear(g_values), clear(g_ways), clear(g_smooths), clear(g_pushes), clear(g_sways), clear(g_states), clear(g_tilts);
}
}
HLE(paintsplash, NativeRateTilt) {
    const uint32_t object = c->r[31];
    if (splits()) {
        std::lock_guard lock(g_lock);
        const auto t = g_tilts.find(object);
        if (t != g_tilts.end() && kept_from_half(t->second.picture) && ldf32(object + kTilt) == t->second.now) {
            if (ldf32(object + kTiltMost) == t->second.now) stf32(object + kTiltMost, t->second.most_from);
            stf32(object + kTilt, t->second.from);
        }
    }
    c->f[11].ps0 = c->f[11].ps1 = ldf32(object + kTilt);
}
HLE(paintsplash, NativeRateTiltUp) {
    const double end = c->f[0].ps0;
    c->f[11].ps0 = c->f[11].ps1 = tilt(c->r[31], (float)c->f[11].ps0, c->f[13].ps0, [&](float now) { return now < end; });
}
HLE(paintsplash, NativeRateTiltDown) {
    const double end = c->f[9].ps0;
    c->f[10].ps0 = c->f[10].ps1 = tilt(c->r[31], (float)c->f[11].ps0, -c->f[12].ps0, [&](float now) { return now > end; });
}
#define NATIVE_RATE_ADD(to, now, one)                                                              \
    HLE(paintsplash, NativeRateAdd_##to##_##now##_##one) {                                        \
        c->f[to].ps0 = c->f[to].ps1 = (float)(c->f[now].ps0 + c->f[one].ps0 * each());        \
    }
#define NATIVE_RATE_SUB(to, now, one)                                                              \
    HLE(paintsplash, NativeRateSub_##to##_##now##_##one) {                                        \
        c->f[to].ps0 = c->f[to].ps1 = (float)(c->f[now].ps0 - c->f[one].ps0 * each());        \
    }
#define NATIVE_RATE_PART(to, one)                                                                  \
    HLE(paintsplash, NativeRatePart_##to##_##one) { c->f[to].ps0 = c->f[to].ps1 = (float)(c->f[one].ps0 * each()); }
#define NATIVE_RATE_COUNT(kind, to, now)                                                           \
    HLE(paintsplash, NativeRate##kind##_##to##_##now) { c->r[to] = count##kind(c, c->r[now]); }
#define NATIVE_RATE_SMOOTH(to, gap, share, now, base, offset)                                      \
    HLE(paintsplash, NativeRateSmooth_##to##_##gap##_##share##_##now##_##base##_##offset) {       \
        c->f[to].ps0 = c->f[to].ps1 = (float)smooth(c->r[base] + offset, c->f[now].ps0, c->f[gap].ps0, c->f[share].ps0); \
    }
#define NATIVE_RATE_SMOOTH_ROUND(to, gap, share, now)                                              \
    HLE(paintsplash, NativeRateSmooth_##to##_##gap##_##share##_##now) {                           \
        c->f[to].ps0 = c->f[to].ps1 = (float)(c->f[gap].ps0 * part(c->f[share].ps0) + c->f[now].ps0); \
    }
// A time that stands at zero in the picture it begins in: the rest of the whole step still belongs to that picture.
#define NATIVE_RATE_ADD_LATER(to, now, one)                                                        \
    HLE(paintsplash, NativeRateAddLater_##to##_##now##_##one) {                                   \
        const int rem = std::min(g_step, g_parts - g_done);                                   \
        const double more = splits() && g_mid && c->f[now].ps0 == 0 ? c->f[one].ps0 * (g_step - rem) / g_step : c->f[one].ps0; \
        c->f[to].ps0 = c->f[to].ps1 = (float)(c->f[now].ps0 + more);                          \
    }
NATIVE_RATE_ADD_LATER(13, 13, 0)
NATIVE_RATE_ADD_LATER(0, 13, 0)
#define NATIVE_RATE_ADD_PART(to, now, share, one)                                                  \
    HLE(paintsplash, NativeRateAddPart_##to##_##now##_##share##_##one) {                          \
        c->f[to].ps0 = c->f[to].ps1 = (float)(c->f[now].ps0 + c->f[share].ps0 * c->f[one].ps0 * each()); \
    }
// What falls when a roll is below the chance is rolled for once in a whole step.
#define NATIVE_RATE_ROLL(roll, chance)                                                             \
    HLE(paintsplash, NativeRateRoll_##roll##_##chance) {                                          \
        cr_set_f(c, 0, whole() ? c->f[roll].ps0 : c->f[chance].ps0, c->f[chance].ps0);        \
    }
// A push that keeps 3/4 of its speed after every whole step: its parts together go as far as the whole one.
namespace {
double kept_after(double kept, double steps) {
    if (steps == 1.0) return kept;
    if (steps == 0.5 && kept >= 0.0) return std::sqrt(kept);
    if (steps == 0.0) return 1.0;
    return std::pow(kept, steps);
}
double slowing_way(Cpu* c) {
    constexpr double kKeeps = 0.75;
    return c->f[0].ps0 * c->f[31].ps0 * (1 - kept_after(kKeeps, units(c->r[31] + 12))) / ((1 - kKeeps) * each());
}
void slowing_kept(Cpu* c) { c->f[0].ps0 = c->f[0].ps1 = (float)(c->f[0].ps0 * kept_after(c->f[13].ps0, units(c->r[31] + 12))); }
double missed(uint32_t at, double one) {
    const Visit v = visit(at);
    return v.missed_ticks ? one * v.missed_ticks / g_step : v.waits ? -one * std::min(g_step, g_parts - g_done) / g_step : 0;
}
}
HLE(paintsplash, NativeRateSlowingBack) { c->f[12].ps0 = c->f[12].ps1 = (float)(c->f[12].ps0 - slowing_way(c)); }
HLE(paintsplash, NativeRateSlowingOn) { c->f[13].ps0 = c->f[13].ps1 = (float)(c->f[13].ps0 + slowing_way(c)); }
HLE(paintsplash, NativeRateSlowingKept) { slowing_kept(c); }
HLE(paintsplash, NativeRateSlowingKeptBack) {
    slowing_kept(c);
    c->f[11].ps0 = c->f[11].ps1 = (float)(c->f[11].ps0 + missed(c->r[31] + 12, c->f[31].ps0));
}
// A time that is set after the times of its whole step have run: when that was in an open sub-step, remaining sub-steps of that whole step do not count yet.
#define NATIVE_RATE_TIME_SET(time, base, offset)                                                   \
    HLE(paintsplash, NativeRateTimeSet_##time##_##base##_##offset) {                              \
        const uint32_t at = c->r[base] + offset;                                              \
        stf32(at, (float)c->f[time].ps0);                                                     \
        if (!splits() || !half_step()) return;                                                \
        std::lock_guard lock(g_lock);                                                         \
        g_visits[at] = {g_picture, 0, true, false};                                           \
    }
NATIVE_RATE_TIME_SET(0, 31, 16) NATIVE_RATE_TIME_SET(11, 30, 20) NATIVE_RATE_TIME_SET(13, 30, 20)
// Times that a decision starts and that run in the same picture: started in the middle of a step, they have run for the whole of it.
#define NATIVE_RATE_UNTIL_FROM(time, end, one, base, offset)                                       \
    HLE(paintsplash, NativeRateUntilFrom_##time##_##end##_##one##_##base##_##offset) {            \
        const double ran = c->f[time].ps0 + missed(c->r[base] + offset, c->f[one].ps0);       \
        c->f[time].ps0 = c->f[time].ps1 = (float)until((float)ran, c->f[end].ps0);            \
        cr_set_f(c, 0, c->f[time].ps0, c->f[end].ps0);                                        \
    }
#define NATIVE_RATE_LEFT_FROM(to, now, one, base, offset)                                          \
    HLE(paintsplash, NativeRateLeftFrom_##to##_##now##_##one##_##base##_##offset) {               \
        const double now_left = c->f[now].ps0;                                                \
        double left = (float)(now_left - c->f[one].ps0 - missed(c->r[base] + offset, c->f[one].ps0)); \
        if (!whole() && now_left > 0) left = std::max(left, kShort);                          \
        c->f[to].ps0 = c->f[to].ps1 = left;                                                   \
    }
#define NATIVE_RATE_ADD_FROM(to, now, one, base, offset)                                           \
    HLE(paintsplash, NativeRateAddFrom_##to##_##now##_##one##_##base##_##offset) {                \
        c->f[to].ps0 = c->f[to].ps1 = (float)(c->f[now].ps0 + c->f[one].ps0 + missed(c->r[base] + offset, c->f[one].ps0)); \
    }
NATIVE_RATE_ADD_FROM(13, 13, 1, 31, 20)
#define NATIVE_RATE_ADD_FIRST(to, now, one, base, offset)                                          \
    HLE(paintsplash, NativeRateAddFirst_##to##_##now##_##one##_##base##_##offset) {               \
        c->f[to].ps0 = c->f[to].ps1 = (float)(c->f[now].ps0 + c->f[one].ps0 * turns(c->r[base] + offset)); \
    }
#define NATIVE_RATE_SUB_FIRST(to, now, one, base, offset)                                          \
    HLE(paintsplash, NativeRateSubFirst_##to##_##now##_##one##_##base##_##offset) {               \
        c->f[to].ps0 = c->f[to].ps1 = (float)(c->f[now].ps0 - c->f[one].ps0 * turns(c->r[base] + offset)); \
    }
#define NATIVE_RATE_DAMP_FIRST(to, now, kept, base, offset)                                        \
    HLE(paintsplash, NativeRateDampFirst_##to##_##now##_##kept##_##base##_##offset) {             \
        c->f[to].ps0 = c->f[to].ps1 = (float)(c->f[now].ps0 * int_pow(c->f[kept].ps0, turns(c->r[base] + offset))); \
    }
#define NATIVE_RATE_UP_ONCE(to, now, base, offset)                                                 \
    HLE(paintsplash, NativeRateUpOnce_##to##_##now##_##base##_##offset) { c->r[to] = c->r[now] + turns(c->r[base] + offset); }
// What falls moves with the speed of now and is faster after the whole step.
#define NATIVE_RATE_FALL(to, now, one, place)                                                      \
    HLE(paintsplash, NativeRateFall_##to##_##now##_##one##_##place) {                             \
        const double more = c->f[one].ps0;                                                    \
        const int rem = splits() ? g_step - (g_parts - g_done) : 0, q = rem > 0 ? rem / g_parts : 0, r = rem > 0 ? rem % g_parts : 0; \
        const double after = q * (q + 1) + 2.0 * (q + 1) * r / g_parts;                       \
        c->f[to].ps0 = c->f[to].ps1 = (float)(c->f[now].ps0 + more * (splits() ? g_wholes : 1)); \
        if (after > 0) c->f[place].ps0 = c->f[place].ps1 = (float)(c->f[place].ps0 + more * after); \
    }
NATIVE_RATE_FALL(0, 11, 8, 12)
NATIVE_RATE_FALL(6, 8, 13, 10)
NATIVE_RATE_FALL(6, 12, 13, 0)
NATIVE_RATE_FALL(13, 11, 13, 12)
NATIVE_RATE_UP_ONCE(10, 10, 3, 0)
NATIVE_RATE_UP_ONCE(12, 12, 31, 2664)
NATIVE_RATE_DAMP_FIRST(31, 31, 0, 31, 20)
NATIVE_RATE_ADD_FIRST(8, 8, 12, 3, 36)
NATIVE_RATE_SUB_FIRST(8, 8, 12, 3, 36)
NATIVE_RATE_ADD_FIRST(30, 8, 9, 30, 80)
NATIVE_RATE_SUB_FIRST(30, 8, 11, 30, 80)
NATIVE_RATE_UNTIL_FROM(0, 8, 7, 29, 24)
NATIVE_RATE_UNTIL_FROM(0, 10, 7, 29, 24)
NATIVE_RATE_UNTIL_FROM(0, 11, 7, 29, 24)
NATIVE_RATE_UNTIL_FROM(11, 12, 31, 31, 12)
NATIVE_RATE_UNTIL_FROM(13, 10, 8, 29, 24)
NATIVE_RATE_UNTIL_FROM(13, 12, 8, 29, 24)
NATIVE_RATE_LEFT_FROM(0, 12, 30, 30, 20)
NATIVE_RATE_LEFT_FROM(12, 12, 13, 3, 16)
NATIVE_RATE_LEFT_FROM(0, 0, 1, 31, 32)
NATIVE_RATE_LEFT_FROM(13, 13, 1, 30, 28)
NATIVE_RATE_LEFT_FROM(9, 9, 0, 29, 64)
NATIVE_RATE_LEFT_FROM(10, 10, 0, 29, 64)
NATIVE_RATE_LEFT_FROM(13, 13, 12, 30, 28)
NATIVE_RATE_ROLL(1, 0)
NATIVE_RATE_ROLL(1, 11)
NATIVE_RATE_UNTIL(0, 8)
NATIVE_RATE_UNTIL(0, 12)
NATIVE_RATE_UNTIL(0, 13)
NATIVE_RATE_UNTIL(0, 31)
NATIVE_RATE_UNTIL(3, 4)
NATIVE_RATE_UNTIL(6, 8)
NATIVE_RATE_UNTIL(7, 8)
NATIVE_RATE_UNTIL(9, 8)
NATIVE_RATE_UNTIL(9, 10)
NATIVE_RATE_UNTIL(10, 0)
NATIVE_RATE_UNTIL(10, 9)
NATIVE_RATE_UNTIL(10, 11)
NATIVE_RATE_UNTIL(10, 13)
NATIVE_RATE_UNTIL(11, 12)
NATIVE_RATE_UNTIL(11, 13)
NATIVE_RATE_UNTIL(12, 0)
NATIVE_RATE_UNTIL(12, 10)
NATIVE_RATE_UNTIL(12, 13)
NATIVE_RATE_UNTIL(13, 0)
NATIVE_RATE_UNTIL(13, 12)
NATIVE_RATE_UNTIL(30, 13)
NATIVE_RATE_PAST(13, 0)
NATIVE_RATE_PAST(13, 31)
NATIVE_RATE_LEFT(0, 0, 1)
NATIVE_RATE_LEFT(0, 0, 12)
NATIVE_RATE_LEFT(0, 0, 13)
NATIVE_RATE_LEFT(0, 13, 30)
NATIVE_RATE_LEFT(7, 7, 30)
NATIVE_RATE_LEFT(11, 0, 11)
NATIVE_RATE_LEFT(11, 11, 31)
NATIVE_RATE_LEFT(12, 12, 13)
NATIVE_RATE_LEFT(12, 9, 8)
NATIVE_RATE_LEFT(12, 13, 31)
NATIVE_RATE_LEFT(13, 11, 30)
NATIVE_RATE_LEFT(13, 13, 0)
NATIVE_RATE_LEFT(13, 13, 1)
NATIVE_RATE_LEFT(13, 13, 12)
NATIVE_RATE_LEFT(13, 13, 31)
HLE(paintsplash, NativeRateAddUntil_9_9_30_8) { c->f[9].ps0 = c->f[9].ps1 = (float)until((float)(c->f[9].ps0 + c->f[30].ps0), c->f[8].ps0); }
NATIVE_RATE_ADD(0, 0, 24)
NATIVE_RATE_ADD(1, 1, 11)
NATIVE_RATE_ADD(1, 1, 12)
NATIVE_RATE_ADD(0, 8, 31)
NATIVE_RATE_ADD(0, 12, 31)
NATIVE_RATE_ADD(3, 0, 31)
NATIVE_RATE_ADD(3, 7, 31)
NATIVE_RATE_ADD(3, 9, 31)
NATIVE_RATE_ADD(3, 11, 30)
NATIVE_RATE_ADD(31, 31, 11)
NATIVE_RATE_ADD(1, 1, 0)
NATIVE_RATE_ADD(3, 12, 31)
NATIVE_RATE_ADD(3, 13, 31)
NATIVE_RATE_ADD(7, 8, 31)
NATIVE_RATE_ADD(7, 10, 31)
NATIVE_RATE_ADD(7, 12, 31)
NATIVE_RATE_ADD(8, 6, 28) NATIVE_RATE_ADD(8, 10, 13)
NATIVE_RATE_ADD(8, 11, 31)
NATIVE_RATE_ADD(8, 12, 31)
NATIVE_RATE_ADD(8, 13, 30)
NATIVE_RATE_ADD(9, 0, 31)
NATIVE_RATE_ADD(9, 8, 31)
NATIVE_RATE_ADD(9, 12, 29)
NATIVE_RATE_ADD(10, 0, 31)
NATIVE_RATE_ADD(10, 6, 31)
NATIVE_RATE_ADD(10, 7, 31)
NATIVE_RATE_ADD(10, 8, 30)
NATIVE_RATE_ADD(10, 9, 28)
NATIVE_RATE_ADD(10, 10, 7)
NATIVE_RATE_ADD(11, 0, 31)
NATIVE_RATE_ADD(11, 7, 12)
NATIVE_RATE_ADD(11, 10, 30)
NATIVE_RATE_ADD(11, 10, 31)
NATIVE_RATE_ADD(11, 11, 0)
NATIVE_RATE_ADD(11, 13, 31)
NATIVE_RATE_ADD(12, 0, 12)
NATIVE_RATE_ADD(12, 0, 30)
NATIVE_RATE_ADD(12, 6, 31)
NATIVE_RATE_ADD(12, 7, 30)
NATIVE_RATE_ADD(12, 7, 31)
NATIVE_RATE_ADD(12, 9, 10)
NATIVE_RATE_ADD(12, 10, 0)
NATIVE_RATE_ADD(12, 10, 13)
NATIVE_RATE_ADD(12, 11, 28)
NATIVE_RATE_ADD(12, 11, 30)
NATIVE_RATE_ADD(13, 8, 12)
NATIVE_RATE_ADD(13, 9, 30)
NATIVE_RATE_ADD(13, 9, 31)
NATIVE_RATE_ADD(13, 10, 28)
NATIVE_RATE_ADD(13, 10, 31)
NATIVE_RATE_ADD(13, 11, 10)
NATIVE_RATE_ADD(13, 13, 0)
NATIVE_RATE_ADD(13, 13, 30)
NATIVE_RATE_ADD_PART(9, 13, 8, 12)
NATIVE_RATE_SUB(8, 31, 12)
NATIVE_RATE_SUB(0, 13, 0)
NATIVE_RATE_SUB(1, 1, 30)
NATIVE_RATE_PART(30, 1)
NATIVE_RATE_SMOOTH(1, 12, 30, 9, 31, 28)
NATIVE_RATE_SMOOTH(7, 0, 13, 7, 31, 4108)
NATIVE_RATE_SMOOTH(9, 8, 31, 0, 31, 176)
NATIVE_RATE_SMOOTH(10, 6, 31, 9, 31, 0)
NATIVE_RATE_SMOOTH(10, 13, 30, 10, 31, 32)
NATIVE_RATE_SMOOTH(11, 10, 8, 11, 31, 44)
NATIVE_RATE_SMOOTH_ROUND(12, 9, 0, 10)
NATIVE_RATE_SMOOTH(13, 12, 8, 13, 31, 48)
NATIVE_RATE_COUNT(Down, 0, 6)
NATIVE_RATE_COUNT(Down, 0, 12)
NATIVE_RATE_COUNT(Down, 4, 4)
NATIVE_RATE_COUNT(Down, 6, 5)
NATIVE_RATE_COUNT(Down, 7, 12)
NATIVE_RATE_COUNT(Down, 8, 6)
NATIVE_RATE_COUNT(Down, 9, 9)
NATIVE_RATE_COUNT(Down, 10, 5)
NATIVE_RATE_COUNT(Down, 10, 10)
NATIVE_RATE_COUNT(Down, 12, 9)
NATIVE_RATE_COUNT(Down, 12, 12)
NATIVE_RATE_COUNT(DownTest, 6, 6)
NATIVE_RATE_COUNT(DownTest, 7, 7)
NATIVE_RATE_COUNT(DownTest, 8, 8)
NATIVE_RATE_COUNT(DownTest, 9, 9)
NATIVE_RATE_COUNT(DownTest, 10, 10)
NATIVE_RATE_COUNT(DownTest, 11, 11)
NATIVE_RATE_COUNT(DownTest, 12, 12)
NATIVE_RATE_COUNT(DownCarryTest, 6, 6)
NATIVE_RATE_COUNT(DownCarryTest, 12, 12)
NATIVE_RATE_COUNT(Down, 12, 7)
NATIVE_RATE_COUNT(Up, 0, 9)
NATIVE_RATE_COUNT(Up, 4, 4)
NATIVE_RATE_COUNT(Up, 5, 5)
NATIVE_RATE_COUNT(Up, 6, 6)
NATIVE_RATE_COUNT(Up, 7, 7)
NATIVE_RATE_COUNT(Up, 10, 10)
NATIVE_RATE_COUNT(Up, 11, 11)
NATIVE_RATE_COUNT(Up, 12, 12)
NATIVE_RATE_COUNT(Up, 0, 12)
HLE(paintsplash, NativeRateAddInt_0_4_3) {
    c->r[0] = c->r[4] + (each() == 1.0f || g_rounds ? c->r[3] : 0u);
}
HLE(paintsplash, NativeRateDown2_0_12) {
    c->r[0] = c->r[12] - (each() == 1.0f || g_rounds ? 2u : 0u);
}
}
