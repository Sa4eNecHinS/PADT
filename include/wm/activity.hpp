#pragma once

#include "activity/activity.hpp"
#include "wm/desktop_state.hpp"

#include <optional>
#include <string_view>

std::optional<ActivityUpdate> parse_activity(WMKind kind, std::string_view event);
