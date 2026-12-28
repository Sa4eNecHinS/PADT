#pragma once

#include <string>

enum class NotificationLevel { Warning, SOS };

// Best effort: notification failures are diagnostic, never fatal.
void notify(NotificationLevel level, const std::string& message);
