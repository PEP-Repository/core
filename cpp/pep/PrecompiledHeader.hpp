// Precompiled header for PEP's own C++ targets, see PEP_PRECOMPILE_HEADERS in cpp/pep/CMakeLists.txt.
// It is compiled once by a separate target, and then force-included into every source of our targets.
// Some targets (using Qt) compile it themselves, so optional parts are only included if the target can find them.
// So it must not change the meaning of any source:
//  - Only include standard and third-party headers that are stable and that many of our sources (indirectly) include.
//    Do not add PEP headers (except generated ones that rarely change), since changing them would rebuild everything.
//  - Only include headers that all our targets may use: e.g. not gtest, which only test targets link to.
// Sources must still #include what they use: builds without PCH (e.g. on Linux, or with PEP_PRECOMPILE_HEADERS=OFF) check that.
// NOLINTBEGIN(misc-include-cleaner)
#pragma once

// Standard library
#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <ranges>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#if __has_include(<boost/version.hpp>)
#include <boost/algorithm/string/case_conv.hpp>
#include <boost/algorithm/string/join.hpp>
#include <boost/algorithm/string/predicate.hpp>
#include <boost/algorithm/string/trim.hpp>
#include <boost/core/noncopyable.hpp>
#include <boost/lexical_cast.hpp>
#include <boost/log/sources/record_ostream.hpp>
#include <boost/log/sources/severity_channel_logger.hpp>
#include <boost/property_tree/ptree.hpp>
// Boost.Asio includes <windows.h> on Windows. Asio defines WIN32_LEAN_AND_MEAN and NOMINMAX for it, as does pep/utils/Platform.hpp.
#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>
#endif

#if __has_include(<rxcpp/rx-lite.hpp>)
#include <rxcpp/rx-lite.hpp>
#include <rxcpp/operators/rx-concat.hpp>
#include <rxcpp/operators/rx-concat_map.hpp>
#include <rxcpp/operators/rx-filter.hpp>
#include <rxcpp/operators/rx-flat_map.hpp>
#include <rxcpp/operators/rx-map.hpp>
#include <rxcpp/operators/rx-reduce.hpp>
#endif

#if __has_include(<google/protobuf/descriptor.h>)
#include <google/protobuf/descriptor.h>
#include <google/protobuf/repeated_field.h>
#include <google/protobuf/util/json_util.h>
#endif

// Generated from messages/Messages.proto
#if __has_include(<Messages.pb.h>)
#include <Messages.pb.h>
#endif

// NOLINTEND(misc-include-cleaner)
