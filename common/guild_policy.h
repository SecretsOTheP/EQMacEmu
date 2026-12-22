#pragma once

#include "rulesys.h"
#include <algorithm>
#include <cstdint>

namespace GuildPolicy {
inline int CreationMinLevel() { return std::max(1, RuleI(Quarm, GuildCreationMinLevel)); }
inline int SelfServiceCooldownDays() { return std::max(0, RuleI(Quarm, GuildSelfServiceCooldownDays)); }
inline int CreationRejectionCooldownHours() { return std::max(0, RuleI(Quarm, GuildCreationRejectionCooldownHours)); }
inline int RequestReviewWindowDays() { return std::max(1, RuleI(Quarm, GuildRequestReviewWindowDays)); }
inline int InstanceLeaderMinLevel() { return std::max(1, RuleI(Quarm, GuildInstanceLeaderMinLevel)); }
inline int InstancePlayerMinLevel() { return std::max(1, RuleI(Quarm, GuildInstancePlayerMinLevel)); }
inline uint32_t ActivityMinAccounts() { return static_cast<uint32_t>(std::max(1, RuleI(Quarm, GuildActivityMinAccounts))); }
inline int ActivityMinLevel() { return std::max(1, RuleI(Quarm, GuildActivityMinLevel)); }
inline int ActivityMinMinutes() { return std::max(0, RuleI(Quarm, GuildActivityMinMinutes)); }
inline int ActivityWindowDays() { return std::max(1, RuleI(Quarm, GuildActivityWindowDays)); }
inline int ActivityEventMinSpreadHours() { return std::max(0, RuleI(Quarm, GuildActivityEventMinSpreadHours)); }
inline uint32_t ShellMinKills() { return static_cast<uint32_t>(std::max(1, RuleI(Quarm, GuildShellMinKills))); }
inline int ShellWindowDays() { return std::max(1, RuleI(Quarm, GuildShellWindowDays)); }
inline unsigned ShellMinMemberPercent() { return static_cast<unsigned>(std::clamp(RuleI(Quarm, GuildShellMinMemberPercent), 0, 100)); }
inline uint32_t AbandonmentDays() { return static_cast<uint32_t>(std::max(1, RuleI(Quarm, GuildAbandonmentDays))); }

// Convert to 64-bit seconds before multiplying so high configured values cannot wrap.
inline int64_t SelfServiceCooldownSeconds() { return static_cast<int64_t>(SelfServiceCooldownDays()) * 86400; }
inline int64_t CreationRejectionCooldownSeconds() { return static_cast<int64_t>(CreationRejectionCooldownHours()) * 3600; }
inline int64_t RequestReviewWindowSeconds() { return static_cast<int64_t>(RequestReviewWindowDays()) * 86400; }
inline uint32_t AbandonmentDeleteDays() { return AbandonmentDays() + 1; }
inline uint32_t AbandonmentWarningDay(uint32_t days, uint32_t days_before) { return days > days_before ? days - days_before : 1; }
} // namespace GuildPolicy
