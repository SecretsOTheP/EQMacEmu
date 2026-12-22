#include "discord_manager.h"
#include "../../common/discord/discord.h"
#include "../events/player_event_logs.h"
#include "../database.h"
#include "../guild_base.h"
#include "../guild_policy.h"
#include "../strings.h"

#include <algorithm>
#include <string_view>
#include <vector>

namespace {
constexpr int MAX_MESSAGE_LENGTH = 1900;
constexpr const char* GuildNotificationDivider = "━━━━━━━━━━━━━━━━━━\n";
constexpr int GUILD_WARNING_MIN_LEVEL = 50;
constexpr int GUILD_WARNING_MAX_LEVEL = 65;
constexpr const char* GuildNotificationLinkedAccounts =
	"(linked.id = a.id OR "
	" (NULLIF(TRIM(a.forum_name), '') IS NOT NULL AND "
	"  LOWER(TRIM(linked.forum_name)) = LOWER(TRIM(a.forum_name))) OR "
	" (a.forum_id > 0 AND linked.forum_id = a.forum_id AND "
	"  (TRIM(a.forum_name) = '' OR TRIM(linked.forum_name) = '')))";

std::string EscapeGuildNotificationField(const char* value)
{
	std::string escaped;
	for (const char ch : std::string_view(value ? value : "")) {
		if (ch == '\r' || ch == '\n') {
			escaped += ' ';
			continue;
		}
		if (std::string_view("\\`*_~|>[]").find(ch) != std::string_view::npos) {
			escaped += '\\';
		}
		escaped += ch;
	}
	return escaped;
}

std::string ForumRequestName(const char* key, const char* fallback_name)
{
	const std::string_view forum(key ? key : "");
	if (forum.starts_with("name:")) {
		return EscapeGuildNotificationField(key + 5);
	}
	if (forum.starts_with("id:")) {
		return fmt::format("Forum ID {}", EscapeGuildNotificationField(key + 3));
	}
	return EscapeGuildNotificationField(fallback_name ? fallback_name : "Unknown");
}

bool SendGuildCreationRequest(Database& database, uint32 request_id, uint32 guild_id, const std::string& webhook_url)
{
	auto request = database.QueryDatabase(fmt::format(
		"SELECT r.guild_name, COALESCE(requester.name, '[missing character]'), "
		"COALESCE(NULLIF(TRIM(a.forum_name), ''), CONCAT('Forum ID ', a.forum_id)), "
		"member_char.name, member_guild.name, member_char.level, "
		"COALESCE(NULLIF(member_rank.title, ''), CASE gm.rank WHEN 0 THEN 'Member' "
		" WHEN 1 THEN 'Officer' WHEN 2 THEN 'Leader' ELSE CONCAT('Rank ', gm.rank) END), "
		"r.forum_request_key, r.repeated_ip, r.forum_request_number "
		"FROM guild_creation_requests r JOIN account a ON a.id = r.account_id "
		"LEFT JOIN character_data requester ON requester.id = r.character_id "
		"LEFT JOIN (account linked "
		"           JOIN character_data member_char ON member_char.account_id = linked.id AND member_char.is_deleted = 0 "
		"           JOIN guild_members gm ON gm.char_id = member_char.id "
		"           JOIN guilds member_guild ON member_guild.id = gm.guild_id "
		"           LEFT JOIN guild_ranks member_rank ON member_rank.guild_id = gm.guild_id AND member_rank.rank = gm.rank) "
		"ON {} "
		"WHERE r.id = {} AND r.pending_guild_id = {} AND r.requested_at > UNIX_TIMESTAMP() - {} "
		"ORDER BY member_char.name, member_char.id",
		GuildNotificationLinkedAccounts, request_id, guild_id, GuildPolicy::RequestReviewWindowSeconds()), false);
	if (!request.Success()) {
		return false;
	}
	if (request.RowCount() == 0) {
		// A GM may have reviewed the request since it was read from the queue.
		return true;
	}

	auto first = request.begin();
	auto details = *first;
	auto message = fmt::format(
		"{}**Guild creation request — Awaiting review**\n\n{}"
		"**Forum request:** {}\n**How many times requested:** {}\n**Review ID:** {}\n"
		"**Reserved Guild ID:** {}\n**Character:** {}\n**Guild name:** {}\n"
		"**GM commands:** `#guildapprove {} {}` | `#guildreject {} {}` | `#guildpending`\n"
		"\n**Guilded characters:**", GuildNotificationDivider,
		details[8][0] == '1' ? "**WARNING: Multiple guild requests from the same IP**\n\n" : "",
		ForumRequestName(details[7], details[2]), details[9] ? details[9] : "Not tracked",
		request_id, guild_id, EscapeGuildNotificationField(details[1]), EscapeGuildNotificationField(details[0]),
		request_id, guild_id, request_id, guild_id);
	if (!details[3]) {
		message += " None";
	} else {
		size_t shown = 0;
		constexpr size_t omission_note_space = 64;
		for (auto row : request) {
			auto line = fmt::format("\n- {} (Level {}, {} in {})", EscapeGuildNotificationField(row[3]),
			                         Strings::ToUnsignedInt(row[5]), EscapeGuildNotificationField(row[6]),
			                         EscapeGuildNotificationField(row[4]));
			if (message.size() + line.size() > MAX_MESSAGE_LENGTH - omission_note_space) {
				break;
			}
			message += line;
			++shown;
		}
		if (shown < request.RowCount()) {
			message += fmt::format("\n- {} more guilded characters", request.RowCount() - shown);
		}
	}
	if (!Discord::SendWebhookMessage(message, webhook_url)) {
		return false;
	}
	if (!database.QueryDatabase(fmt::format(
		"UPDATE guild_creation_requests SET discord_notice_pending = 0 "
		"WHERE id = {} AND discord_notice_pending = 1", request_id), false).Success()) {
		return false;
	}
	return true;
}

bool SendGuildCreationNotifications(Database& database)
{
	auto queued = database.QueryDatabase(std::string(
		"SELECT r.id, r.guild_id, r.status, r.guild_name, r.reviewed_at, r.forum_request_key, "
		"COALESCE(reviewer.name, CONCAT('Character ID ', r.reviewer_character_id), '[unknown GM]'), TRIM(w.webhook_url), "
		"COALESCE(applicant.name, CONCAT('Character ID ', r.character_id)), "
		"COALESCE(joined_guild.name, CONCAT('Guild ID ', r.cancelled_joined_guild_id)), r.forum_request_number, "
		"COALESCE(NULLIF(TRIM(a.forum_name), ''), CONCAT('Forum ID ', NULLIF(a.forum_id, 0))) "
		"FROM guild_creation_requests r "
		"JOIN discord_webhooks w ON w.webhook_type = 'guild_creation_request' "
		"AND w.deleted_at IS NULL AND NULLIF(TRIM(w.webhook_url), '') IS NOT NULL "
		"LEFT JOIN character_data reviewer ON reviewer.id = r.reviewer_character_id "
		"LEFT JOIN character_data applicant ON applicant.id = r.character_id "
		"LEFT JOIN account a ON a.id = r.account_id "
		"LEFT JOIN guilds joined_guild ON joined_guild.id = r.cancelled_joined_guild_id "
		"WHERE (r.discord_notice_pending = 1 AND r.pending_guild_id IS NOT NULL) "
		"OR (r.discord_review_notice_pending = 1 AND r.status IN ('approved', 'rejected', 'expired', 'cancelled')) "
		"ORDER BY COALESCE(r.discord_notice_queued_at, FROM_UNIXTIME(r.requested_at)), r.id LIMIT 10"), false);
	if (!queued.Success()) {
		return false;
	}

	for (auto row : queued) {
		const auto request_id = Strings::ToUnsignedInt(row[0]);
		if (Strings::EqualFold(row[2], "pending")) {
			if (!SendGuildCreationRequest(database, request_id, Strings::ToUnsignedInt(row[1]), row[7])) {
				return false;
			}
			continue;
		}

		const bool expired = Strings::EqualFold(row[2], "expired");
		const bool cancelled = Strings::EqualFold(row[2], "cancelled");
		const char* outcome = "Rejected";
		if (cancelled) {
			outcome = "Cancelled";
		} else if (expired) {
			outcome = "Expired";
		} else if (Strings::EqualFold(row[2], "approved")) {
			outcome = "Approved";
		}
		auto message = fmt::format(
			"{}**Guild creation request — {}**\n\n**Forum request:** {}\n**How many times requested:** {}\n"
			"**Review ID:** {}\n**Guild name:** {}\n**Guild ID:** {}\n",
			GuildNotificationDivider, outcome, ForumRequestName(row[5], row[11]), row[10] ? row[10] : "Not tracked", request_id,
			EscapeGuildNotificationField(row[3]), row[1] ? row[1] : "Unassigned");
		if (cancelled) {
			message += fmt::format("{} joined {}. The reserved guild ID was released.\n",
				EscapeGuildNotificationField(row[8]), EscapeGuildNotificationField(row[9]));
		} else if (expired) {
			message += "The request expired without GM review.\n";
		} else {
			message += fmt::format("**{} by:** {}\n", outcome, EscapeGuildNotificationField(row[6]));
		}
		message += fmt::format("**{}:** <t:{}:f>",
			expired || cancelled ? outcome : "Reviewed", Strings::ToUnsignedInt(row[4]));
		if (!Discord::SendWebhookMessage(message, row[7])) {
			return false;
		}
		if (!database.QueryDatabase(fmt::format(
			"UPDATE guild_creation_requests SET discord_review_notice_pending = 0 "
			"WHERE id = {} AND discord_review_notice_pending = 1", request_id), false).Success()) {
			return false;
		}
	}
	return true;
}

bool SendGuildDisbandNotifications(Database& database)
{
	auto queued = database.QueryDatabase(std::string(
		"SELECT r.id, r.guild_id, g.name, COALESCE(c.name, '[missing character]'), r.requested_at, TRIM(w.webhook_url) "
		"FROM guild_disband_requests r "
		"JOIN guilds g ON g.id = r.guild_id "
		"LEFT JOIN character_data c ON c.id = r.character_id "
		"JOIN discord_webhooks w ON w.webhook_type = 'guild_creation_request' "
		"AND w.deleted_at IS NULL AND NULLIF(TRIM(w.webhook_url), '') IS NOT NULL "
		"WHERE r.discord_notice_pending = 1 AND r.status = 'pending' ORDER BY r.id LIMIT 10"), false);
	if (!queued.Success()) {
		return false;
	}

	for (auto row : queued) {
		const auto request_id = Strings::ToUnsignedInt(row[0]);
		const auto guild_id = Strings::ToUnsignedInt(row[1]);
		auto roster = database.QueryDatabase(fmt::format(
			"SELECT COUNT(*), COUNT(DISTINCT "
			"COALESCE(CONCAT('forum:', NULLIF(LOWER(TRIM(a.forum_name)), '')), "
			"  CASE WHEN a.forum_id > 0 THEN COALESCE("
			"    (SELECT CONCAT('forum:', LOWER(TRIM(linked.forum_name))) FROM account linked "
			"     WHERE linked.forum_id = a.forum_id AND NULLIF(TRIM(linked.forum_name), '') IS NOT NULL "
			"     ORDER BY linked.id LIMIT 1), CONCAT('forum-id:', a.forum_id)) "
			"  ELSE CONCAT('account:', c.account_id) END)) "
			"FROM guild_members gm JOIN character_data c ON c.id = gm.char_id AND c.is_deleted = 0 "
			"LEFT JOIN account a ON a.id = c.account_id WHERE gm.guild_id = {}", guild_id), false);
		if (!roster.Success() || roster.RowCount() != 1) {
			return false;
		}
		auto totals = *roster.begin();
		const auto message = fmt::format(
			"{}**Guild disband request #{} — Awaiting review**\n\n**Guild:** {} (ID {})\n"
			"**Requested by:** {}\n**Requested:** <t:{}:f>\n"
			"**Guild roster size:** {} characters across {} player accounts\n"
			"Verify the Discord petition before approving.\n"
			"**GM commands:** `#guilddisbandreview approve {}` | `#guilddisbandreview reject {}`",
			GuildNotificationDivider, request_id, EscapeGuildNotificationField(row[2]), guild_id, EscapeGuildNotificationField(row[3]),
			Strings::ToUnsignedInt(row[4]), Strings::ToUnsignedInt(totals[0]), Strings::ToUnsignedInt(totals[1]),
			request_id, request_id);
		if (!Discord::SendWebhookMessage(message, row[5])) {
			return false;
		}
		if (!database.QueryDatabase(fmt::format(
			"UPDATE guild_disband_requests SET discord_notice_pending = 0 "
			"WHERE id = {} AND discord_notice_pending = 1", request_id), false).Success()) {
			return false;
		}
	}
	return true;
}

bool SendGuildCreationWarnings(Database& database)
{
	auto queued = database.QueryDatabase(std::string(
		"SELECT t.id, t.guild_name, COALESCE(c.name, '[missing character]'), "
		"COALESCE(NULLIF(TRIM(a.forum_name), ''), CONCAT('Game account ID ', t.account_id)), "
		"t.warn_blocked_name, t.warn_repeated_ip, t.attempted_at, TRIM(w.webhook_url) "
		"FROM guild_creation_attempts t "
		"LEFT JOIN character_data c ON c.id = t.character_id "
		"LEFT JOIN account a ON a.id = t.account_id "
		"JOIN discord_webhooks w ON w.webhook_type = 'guild_creation_request' "
		"AND w.deleted_at IS NULL AND NULLIF(TRIM(w.webhook_url), '') IS NOT NULL "
		"WHERE t.discord_notice_pending = 1 ORDER BY t.id LIMIT 10"), false);
	if (!queued.Success()) {
		return false;
	}

	for (auto row : queued) {
		auto message = fmt::format("{}**Guild submission warning — Attempt #{}**\n\n",
			GuildNotificationDivider, row[0]);
		if (row[5][0] == '1') {
			message += "**WARNING: Multiple guild requests from the same IP**\n";
		}
		if (row[4][0] == '1') {
			message += "**WARNING: Guild request using banned words**\n";
		}
		message += fmt::format(
			"\n**Guild name:** {}\n**Character:** {}\n**Forum account:** {}\n"
			"**Submitted:** <t:{}:f>",
			EscapeGuildNotificationField(row[1]), EscapeGuildNotificationField(row[2]),
			EscapeGuildNotificationField(row[3]), Strings::ToUnsignedInt(row[6]));

		auto roster = database.QueryDatabase(fmt::format(
			"SELECT ch.name, ch.level, COALESCE(g.name, 'Unguilded'), "
			"CASE WHEN g.leader = ch.id THEN 'Leader' WHEN gm.rank = 1 THEN 'Officer' "
			"WHEN g.id IS NOT NULL THEN 'Member' ELSE '' END "
			"FROM guild_creation_attempts t "
			"JOIN account a ON a.id = t.account_id "
			"JOIN account linked ON {} "
			"JOIN character_data ch ON ch.account_id = linked.id AND ch.is_deleted = 0 "
			"LEFT JOIN guild_members gm ON gm.char_id = ch.id "
			"LEFT JOIN guilds g ON g.id = gm.guild_id "
			"WHERE t.id = {} AND (ch.level BETWEEN {} AND {} OR (g.id > 1 AND g.leader = ch.id)) "
			"ORDER BY COALESCE(g.id > 1 AND g.leader = ch.id, 0) DESC, ch.level DESC, ch.name, ch.id",
			GuildNotificationLinkedAccounts, row[0], GUILD_WARNING_MIN_LEVEL, GUILD_WARNING_MAX_LEVEL), false);
		if (!roster.Success()) {
			return false;
		}
		message += fmt::format("\n\n**Linked characters, levels {}–{}, plus guild leaders:**",
			GUILD_WARNING_MIN_LEVEL, GUILD_WARNING_MAX_LEVEL);
		if (roster.RowCount() == 0) {
			message += " None";
		}
		size_t shown = 0;
		constexpr size_t omission_note_space = 64;
		for (auto character : roster) {
			const auto role = character[3][0] ? fmt::format("{} in {}", character[3], EscapeGuildNotificationField(character[2])) :
				EscapeGuildNotificationField(character[2]);
			const auto line = fmt::format("\n- {} (Level {}, {})", EscapeGuildNotificationField(character[0]),
				Strings::ToUnsignedInt(character[1]), role);
			if (message.size() + line.size() > MAX_MESSAGE_LENGTH - omission_note_space) {
				break;
			}
			message += line;
			++shown;
		}
		if (shown < roster.RowCount()) {
			message += fmt::format("\n- {} more characters", roster.RowCount() - shown);
		}

		if (!Discord::SendWebhookMessage(message, row[7])) {
			return false;
		}
		if (!database.QueryDatabase(fmt::format(
			"UPDATE guild_creation_attempts SET discord_notice_pending = 0 "
			"WHERE id = {} AND discord_notice_pending = 1", row[0]), false).Success()) {
			return false;
		}
	}
	return true;
}

// Orphaned guilds, and staff leadership changes and disbands.
bool SendGuildLeadershipNotifications(Database& database)
{
	constexpr const char* webhook_join =
		"JOIN discord_webhooks w ON w.webhook_type = 'guild_creation_request' "
		"AND w.deleted_at IS NULL AND NULLIF(TRIM(w.webhook_url), '') IS NOT NULL ";

	auto orphans = database.QueryDatabase(fmt::format(
		"SELECT o.guild_id, o.leader_id, COALESCE(g.name, CONCAT('Guild ID ', o.guild_id)), o.first_seen, "
		"CASE WHEN c.id IS NULL THEN 'missing' WHEN c.is_deleted <> 0 THEN 'deleted' ELSE 'not in the guild' END, "
		"COALESCE(NULLIF(TRIM(a.forum_name), ''), CONCAT('Game account ID ', g.leader_account_id)), "
		"(SELECT COUNT(*) FROM guild_members gm WHERE gm.guild_id = o.guild_id), TRIM(w.webhook_url) "
		"FROM guild_orphan_warnings o LEFT JOIN guilds g ON g.id = o.guild_id "
		"LEFT JOIN character_data c ON c.id = o.leader_id "
		"LEFT JOIN account a ON a.id = NULLIF(g.leader_account_id, 0) {}"
		"WHERE o.discord_notice_pending = 1 AND o.resolved_at IS NULL ORDER BY o.first_seen LIMIT 10", webhook_join), false);
	if (!orphans.Success()) {
		return false;
	}
	for (auto row : orphans) {
		const auto message = fmt::format(
			"{}**Guild without an active leader**\n\n**Guild:** {} (ID {})\n**Leader character ID:** {} ({})\n"
			"**Last known leader account:** {}\n**Members:** {}\n**Found:** <t:{}:f>\n"
			"This guild still counts against the last known leader's forum account.\n"
			"**GM commands:** `#guild roster {}` | `#guild set leader {} <member> <petition>` | `#guild delete {} <petition>`",
			GuildNotificationDivider, EscapeGuildNotificationField(row[2]), row[0], row[1], row[4],
			EscapeGuildNotificationField(row[5]), Strings::ToUnsignedInt(row[6]), Strings::ToUnsignedInt(row[3]),
			row[0], row[0], row[0]);
		if (!Discord::SendWebhookMessage(message, row[7])) {
			return false;
		}
		if (!database.QueryDatabase(fmt::format(
			"UPDATE guild_orphan_warnings SET discord_notice_pending = 0 WHERE guild_id = {} AND leader_id = {}",
			Strings::ToUnsignedInt(row[0]), Strings::ToUnsignedInt(row[1])), false).Success()) {
			return false;
		}
	}

	// Abandonment clock: staff see the first and final-week warning stages.
	auto abandoned = database.QueryDatabase(fmt::format(
		"SELECT n.guild_id, g.name, COALESCE(c.name, CONCAT('Character ID ', n.leader_id)), n.stage, n.leader_last_login, "
		"(SELECT COUNT(*) FROM guild_members gm WHERE gm.guild_id = n.guild_id), TRIM(w.webhook_url) "
		"FROM guild_abandonment_notices n JOIN guilds g ON g.id = n.guild_id AND g.abandonment_started_at > 0 "
		"LEFT JOIN character_data c ON c.id = n.leader_id {}"
		"WHERE n.discord_notice_pending = 1 AND NOT EXISTS (SELECT 1 FROM rule_values "
		"WHERE rule_name = 'Quarm:EnableGuildAutomaticAbandonment' AND LOWER(TRIM(rule_value)) IN ('false','0','off','no')) "
		"ORDER BY n.stage_at LIMIT 10", webhook_join), false);
	if (!abandoned.Success()) {
		return false;
	}
	for (auto row : abandoned) {
		const auto stage = Strings::ToUnsignedInt(row[3]);
		const auto message = fmt::format(
			"{}**Guild abandonment timer: {} days**\n\n**Guild:** {} (ID {})\n**Leader:** {}\n**Timer clock:** <t:{}:f>\n"
			"**Members:** {}\nThe guild is deleted automatically at {} days unless the leader logs in or a GM transfers ownership.\n"
			"**GM commands:** `#guild roster {}` | `#guild set leader {} <member> <petition>`",
			GuildNotificationDivider, stage, EscapeGuildNotificationField(row[1]), row[0], EscapeGuildNotificationField(row[2]),
			Strings::ToUnsignedInt(row[4]), Strings::ToUnsignedInt(row[5]), GuildPolicy::AbandonmentDeleteDays(), row[0], row[0]);
		if (!Discord::SendWebhookMessage(message, row[6])) {
			return false;
		}
		if (!database.QueryDatabase(fmt::format(
			"UPDATE guild_abandonment_notices SET discord_notice_pending = 0 WHERE guild_id = {} AND stage = {}",
			Strings::ToUnsignedInt(row[0]), stage), false).Success()) {
			return false;
		}
	}

	// The world queues one durable staff alert per outage. Only the Discord worker sends it.
	auto skipped = database.QueryDatabase(fmt::format(
		"SELECT d.id, d.value, TRIM(w.webhook_url) FROM data_buckets d {}"
		"WHERE d.`key` = 'guild_activity_skip_notice' ORDER BY d.id LIMIT 10", webhook_join), false);
	if (!skipped.Success()) {
		return false;
	}
	for (auto row : skipped) {
		const auto message = fmt::format("{}**Guild activity check skipped:** {}",
			GuildNotificationDivider, EscapeGuildNotificationField(row[1]));
		if (!Discord::SendWebhookMessage(message, row[2])) {
			return false;
		}
		if (!database.QueryDatabase(fmt::format(
			"DELETE FROM data_buckets WHERE id = {} AND `key` = 'guild_activity_skip_notice'", row[0]), false).Success()) {
			return false;
		}
	}

	// One weekly report keyed by the Monday date in U.S. Central time.
	// A failed Monday check can catch up on the next successful daily evaluation.

	auto report_due = database.QueryDatabase(fmt::format(
		"SELECT d.value, TRIM(w.webhook_url), (SELECT COUNT(DISTINCT day.`key`) FROM data_buckets day "
		"WHERE day.`key` >= CONCAT('guild_activity_skipped_day:', DATE_FORMAT(STR_TO_DATE(d.value,'%Y-%m-%d') - INTERVAL 7 DAY,'%Y-%m-%d')) "
		"AND day.`key` < CONCAT('guild_activity_skipped_day:', d.value)) FROM data_buckets d {}"
		"WHERE d.`key` = 'guild_activity_report_due' AND CHAR_LENGTH(d.value) = 10 AND NOT EXISTS (SELECT 1 FROM data_buckets s "
		"WHERE s.`key` = 'guild_activity_report_sent' AND s.value = d.value) LIMIT 1", webhook_join), false);
	if (!report_due.Success()) {
		return false;
	}
	for (auto due : report_due) {
		const std::string week = due[0] ? due[0] : "";
		const std::string webhook_url = due[1] ? due[1] : "";
		const auto skipped_days = Strings::ToUnsignedInt(due[2]);
		const bool gate_enabled = RuleB(Quarm, EnableGuildActivityGate);
		auto listed = database.QueryDatabase(std::string(
			"SELECT s.guild_id, g.name, s.eligible, s.shell_flag, s.active_accounts, s.boss_kills, "
			"s.boss_participants, s.boss_host_members, "
			"EXISTS (SELECT 1 FROM account a WHERE a.force_guild_id = g.id) "
			"FROM guild_activity_status s JOIN guilds g ON g.id = s.guild_id ORDER BY g.name"), false);
		if (!listed.Success()) {
			return false;
		}

		std::vector<std::string> sealed_shell_lines;
		std::vector<std::string> open_shell_lines;
		std::vector<std::string> sealed_clear_lines;
		std::vector<std::string> enabled_lines;
		for (auto row : listed) {
			const bool eligible = Strings::ToUnsignedInt(row[2]) != 0;
			const bool shell = Strings::ToUnsignedInt(row[3]) != 0;
			const auto accounts = Strings::ToUnsignedInt(row[4]);
			std::string line = fmt::format("- **{}** (ID {}) | Active {}/{}",
				EscapeGuildNotificationField(row[1]), row[0], accounts, GuildPolicy::ActivityMinAccounts());
			if (eligible && accounts < GuildPolicy::ActivityMinAccounts()) {
				if (Strings::ToUnsignedInt(row[8]) != 0) {
					line += " | Assigned (exempt)";
				}
			}
			if (shell) {
				const auto participants = Strings::ToUnsignedInt(row[6]);
				const auto host_members = Strings::ToUnsignedInt(row[7]);
				line += fmt::format(" | Guild members {}% | {} participants, {} kills",
					participants == 0 ? 100 : static_cast<uint64>(host_members) * 100 / participants,
					participants, Strings::ToUnsignedInt(row[5]));
				auto& section = eligible ? open_shell_lines : sealed_shell_lines;
				section.push_back(std::move(line));
			} else {
				auto& section = eligible ? enabled_lines : sealed_clear_lines;
				section.push_back(std::move(line));
			}
		}

		const auto open = open_shell_lines.size() + enabled_lines.size();
		const auto sealed = sealed_shell_lines.size() + sealed_clear_lines.size();
		const auto flagged = sealed_shell_lines.size() + open_shell_lines.size();

		// Each guild appears once. Continue the current status heading across page breaks.
		std::vector<std::string> posts;
		std::string current = fmt::format(
			"{}**Weekly guild activity report: week of {}** (STAFF ONLY)\n"
			"Activity enforcement: {}\n"
			"Guilds: {} | Enabled: {} | Disabled: {} | Shell Flagged: {}\n"
			"Check skipped {} days last week\n"
			"Activity = {} accounts with a {}+ guild character, "
			"{} minutes played and demonstrated activity in {} days. Shell = members under {}% of raid boss participation over {} days ({}+ kills).\n",
			GuildNotificationDivider, week, gate_enabled ? "ON" : "OFF (projected eligibility; activity does not restrict access)",
			open + sealed, open, sealed, flagged, skipped_days, GuildPolicy::ActivityMinAccounts(),
			GuildPolicy::ActivityMinLevel(), GuildPolicy::ActivityMinMinutes(), GuildPolicy::ActivityWindowDays(),
			GuildPolicy::ShellMinMemberPercent(), GuildPolicy::ShellWindowDays(), GuildPolicy::ShellMinKills());
		const auto add_section = [&](const std::string& title, const std::vector<std::string>& lines) {
			const auto heading = fmt::format("**{} ({})**\n", title, lines.size());
			const auto continued = fmt::format("**{} (continued)**\n", title);
			const auto new_post = [&]() {
				posts.push_back(current);
				current = fmt::format("**Weekly guild activity report: week of {} (continued)**\n", week);
			};
			const auto first = lines.empty() ? std::string("- none") : lines.front();
			if (current.size() + heading.size() + first.size() + 2 > 1900) {
				new_post();
			}
			current += "\n" + heading;
			if (lines.empty()) {
				current += "- none\n";
				return;
			}
			for (const auto& line : lines) {
				if (current.size() + line.size() + 1 > 1900) {
					new_post();
					current += continued;
				}
				current += line + "\n";
			}
		};
		add_section("🔴 DISABLED - SHELL FLAGGED", sealed_shell_lines);
		add_section("🟠 ENABLED - SHELL FLAGGED", open_shell_lines);
		add_section("🟡 DISABLED", sealed_clear_lines);
		add_section("🟢 ENABLED", enabled_lines);
		posts.push_back(current);

		for (const auto& post : posts) {
			if (!Discord::SendWebhookMessage(post, webhook_url)) {
				return false;
			}
		}
		if (!database.QueryDatabase(std::string(
				"DELETE FROM data_buckets WHERE `key` = 'guild_activity_report_sent'"), false).Success() ||
			!database.QueryDatabase(fmt::format(
				"INSERT INTO data_buckets (`key`, `value`, expires) VALUES ('guild_activity_report_sent', '{}', 0)",
				Strings::Escape(week)), false).Success()) {
			return false;
		}
	}

	auto actions = database.QueryDatabase(fmt::format(
		"SELECT s.id, s.guild_id, s.guild_name, s.action, "
		"COALESCE(old_leader.name, CONCAT('Character ID ', s.old_leader_id)), "
		"COALESCE(new_leader.name, CONCAT('Character ID ', s.new_leader_id)), "
		"COALESCE(reviewer.name, CONCAT('Character ID ', s.reviewer_character_id)), s.reason, s.acted_at, TRIM(w.webhook_url) "
		"FROM guild_staff_actions s "
		"LEFT JOIN character_data old_leader ON old_leader.id = s.old_leader_id "
		"LEFT JOIN character_data new_leader ON new_leader.id = s.new_leader_id "
		"LEFT JOIN character_data reviewer ON reviewer.id = s.reviewer_character_id {}"
		"WHERE s.discord_notice_pending = 1 ORDER BY s.id LIMIT 10", webhook_join), false);
	if (!actions.Success()) {
		return false;
	}
	for (auto row : actions) {
		const bool abandoned = Strings::EqualFold(row[3], "abandoned");
		const bool disband = abandoned || Strings::EqualFold(row[3], "disband");
		auto message = fmt::format("{}**{}**\n\n**Guild:** {} (ID {})\n",
			GuildNotificationDivider, abandoned ? "Abandoned guild deleted" : disband ? "Staff guild disband" : "Staff guild leader change",
			EscapeGuildNotificationField(row[2]), row[1]);
		message += disband ?
			fmt::format("**Previous leader:** {}\n", EscapeGuildNotificationField(row[4])) :
			fmt::format("**Leader:** {} → {}\n", EscapeGuildNotificationField(row[4]), EscapeGuildNotificationField(row[5]));
		message += fmt::format("**By:** {}\n**Petition or reason:** {}\n**When:** <t:{}:f>",
			abandoned ? std::string("Automatic (abandonment)") : EscapeGuildNotificationField(row[6]),
			EscapeGuildNotificationField(row[7]), Strings::ToUnsignedInt(row[8]));
		if (!Discord::SendWebhookMessage(message, row[9])) {
			return false;
		}
		if (!database.QueryDatabase(fmt::format(
			"UPDATE guild_staff_actions SET discord_notice_pending = 0 WHERE id = {}", Strings::ToUnsignedInt(row[0])), false).Success()) {
			return false;
		}
	}

	return true;
}

bool SendGuildSlotWarnings(Database& database)
{
	auto queued = database.QueryDatabase(std::string(
		"SELECT s.id, s.available_slots, TRIM(w.webhook_url) FROM guild_slot_warnings s "
		"JOIN discord_webhooks w ON w.webhook_type = 'guild_creation_request' "
		"AND w.deleted_at IS NULL AND NULLIF(TRIM(w.webhook_url), '') IS NOT NULL "
		"ORDER BY s.id LIMIT 10"), false);
	if (!queued.Success()) {
		return false;
	}

	for (auto row : queued) {
		const auto slots = Strings::ToUnsignedInt(row[1]);
		const auto message = fmt::format("{}**Guild capacity warning**\n\n**Available guild IDs: {}**\n"
			"Pending requests and IDs protected from reuse are excluded.",
			GuildNotificationDivider, slots);
		if (!Discord::SendWebhookMessage(message, row[2])) {
			return false;
		}
		if (!database.QueryDatabase(fmt::format(
			"DELETE FROM guild_slot_warnings WHERE id = {}", Strings::ToUnsignedInt(row[0])), false).Success()) {
			return false;
		}
	}
	return true;
}
}

void DiscordManager::QueueWebhookMessage(uint32 webhook_id, const std::string &message)
{
	std::lock_guard lock(webhook_queue_lock);
	webhook_message_queue[webhook_id].emplace_back(message);
}

void DiscordManager::ProcessMessageQueue(Database& database)
{
	const auto now = std::chrono::steady_clock::now();
	if (now >= next_guild_notification_poll) {
		const bool creation_delivered = SendGuildCreationNotifications(database);
		const bool disband_delivered = SendGuildDisbandNotifications(database);
		const bool warnings_delivered = SendGuildSlotWarnings(database);
		const bool attempt_warnings_delivered = SendGuildCreationWarnings(database);
		const bool leadership_delivered = SendGuildLeadershipNotifications(database);
		next_guild_notification_poll = std::chrono::steady_clock::now() +
			(creation_delivered && disband_delivered && warnings_delivered && attempt_warnings_delivered &&
			 leadership_delivered ? std::chrono::seconds(5) : std::chrono::minutes(1));
	}

	std::map<uint32, std::vector<std::string>> queued;
	{
		std::lock_guard lock(webhook_queue_lock);
		queued.swap(webhook_message_queue);
	}
	for (auto &q : queued) {
		LogDiscord("Processing [{}] messages in queue for webhook ID [{}]...", q.second.size(), q.first);

		if (q.first >= MAX_DISCORD_WEBHOOK_ID) {
			LogDiscord("Out of bounds webhook ID [{}] max [{}]", q.first, MAX_DISCORD_WEBHOOK_ID);
			continue;
		}

		auto        webhook  = LogSys.GetDiscordWebhooks()[q.first];
		std::string message;

		for (auto& m : q.second) {
			// next message would become too large
			bool next_message_too_large = ((int)m.length() + (int)message.length()) > MAX_MESSAGE_LENGTH;
			if (next_message_too_large) {
				Discord::SendWebhookMessage(
					message,
					webhook.webhook_url
				);
				message.clear();
			}

			message += m;

			// one single message was too large
			// this should rarely happen but the message will need to be split
			if ((int)message.length() > MAX_MESSAGE_LENGTH) {
				for (unsigned mi = 0; mi < message.length(); mi += MAX_MESSAGE_LENGTH) {
					Discord::SendWebhookMessage(
						message.substr(mi, MAX_MESSAGE_LENGTH),
						webhook.webhook_url
					);
				}
				message.clear();
			}
		}

		// final flush
		if (!message.empty()) {
			Discord::SendWebhookMessage(
				message,
				webhook.webhook_url
			);
		}
	}
}

void DiscordManager::QueuePlayerEventMessage(const PlayerEvent::PlayerEventContainer &e)
{
	auto w = player_event_logs.GetDiscordWebhookUrlFromEventType(e.player_event_log.event_type_id);
	if (!w.empty()) {
		Discord::SendPlayerEventMessage(e, w);
	}
}