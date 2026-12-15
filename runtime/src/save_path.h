// SPDX-License-Identifier: MPL-2.0
#pragma once
namespace ss {
enum class SavePath { Auto, Streaming, Fast };
inline constexpr bool use_streaming_save(SavePath value,bool android) {
    return value==SavePath::Streaming || (value==SavePath::Auto && android);
}
inline constexpr bool use_streaming_save(SavePath value) {
#ifdef __ANDROID__
    return use_streaming_save(value,true);
#else
    return use_streaming_save(value,false);
#endif
}
}
