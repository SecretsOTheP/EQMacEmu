#include "../../common/name_filter.h"
#include "../../common/guild_policy.h"
#include "../client.h"
#include "../guild_mgr.h"
#include "../worldserver.h"

#include <charconv>

void command_guildform(Client* c, const Seperator* sep)
{
	c->Message(Chat::White, "Guild Creator Agreement");
	c->Message(Chat::White, "Guild names must be %d to %d characters. Use letters with single spaces or hyphens between words. Spaces and hyphens count.",
		NameFilter::MinGuildNameLength, NameFilter::MaxGuildNameLength);
	c->Message(Chat::White, "Staff titles are reserved. Inappropriate guild names may result in GM action.");
	c->Message(Chat::White, "You must be unguilded and have a level %d or higher character on a game account linked to your forum account.",
		GuildPolicy::CreationMinLevel());
	c->Message(Chat::White, "You may lead one guild per forum account. A %d-day cooldown applies to your account, forum account, and IP.", GuildPolicy::SelfServiceCooldownDays());
	c->Message(Chat::White, "A GM rejection starts a %d-hour cooldown before you can submit another request.", GuildPolicy::CreationRejectionCooldownHours());
	c->Message(Chat::White, "A request expires if a GM has not reviewed it after %d days.", GuildPolicy::RequestReviewWindowDays());
	c->Message(Chat::White, "A guild leader cannot leave the guild or delete their character. Petition a GM to transfer leadership or disband the guild first.");
	c->Message(Chat::White, "By submitting a guild name, you agree to these rules.");

	if (!sep->arg[1][0]) {
		const auto eligibility = guild_mgr.GuildCreationEligibility(c->AccountID());
		if (!eligibility.empty()) {
			c->Message(Chat::Red, "%s", eligibility.c_str());
		}
		c->Message(Chat::White, "To submit your name for final GM approval, type #guildform <guild name>.");
		return;
	}

	std::string message;
	const bool queued = guild_mgr.ChangePlayerGuild(
		c->CharacterID(), c->AccountID(), c->GetIP(), sep->argplus[1], 0, message);
	if (!queued) {
		c->Message(Chat::Red, "Guild request failed. %s", message.c_str());
		return;
	}
	c->Message(Chat::White, "%s", message.c_str());
	worldserver.SendEmoteMessage(nullptr, 0, AccountStatus::GMAdmin, Chat::Yellow,
		"[Guild Review] %s: %s Use #guildpending.", c->GetName(), message.c_str());
}

void command_guildpending(Client* c, const Seperator* sep)
{
	if (c->Admin() < AccountStatus::GMAdmin) {
		c->Message(Chat::Red, "Only a GM administrator can review guild creation requests.");
		return;
	}
	if (sep->arg[1][0]) {
		c->Message(Chat::White, "Usage: #guildpending");
		return;
	}
	if (!guild_mgr.ReservePendingGuildCreationIds()) {
		c->Message(Chat::Red, "Unable to reserve guild IDs for pending requests. Please try again.");
		return;
	}

	auto result = database.QueryDatabase(std::string(
		"SELECT r.id, r.guild_id, r.guild_name, COALESCE(ch.name, '[missing character]'), FROM_UNIXTIME(r.requested_at), "
		"r.forum_request_number, CASE WHEN LEFT(r.forum_request_key, 5) = 'name:' THEN SUBSTRING(r.forum_request_key, 6) "
		"WHEN LEFT(r.forum_request_key, 3) = 'id:' THEN CONCAT('Forum ID ', SUBSTRING(r.forum_request_key, 4)) END "
		"FROM guild_creation_requests r LEFT JOIN character_data ch ON ch.id = r.character_id "
		"WHERE r.status = 'pending' ORDER BY r.id"), false);
	if (!result.Success()) {
		c->Message(Chat::Red, "Unable to read the guild creation queue.");
		return;
	}
	if (result.RowCount() == 0) {
		c->Message(Chat::White, "There are no pending guild creation requests.");
		return;
	}
	for (auto row : result) {
		const auto forum_request = row[5] ? fmt::format("{} #{}", row[6] ? row[6] : "Forum", row[5]) : "Unnumbered";
		c->Message(Chat::White, "Forum request %s | Review ID: %s | Reserved Guild ID: %s | Guild %s | Requested by %s | %s",
			forum_request.c_str(), row[0], row[1] ? row[1] : "none", row[2], row[3], row[4]);
	}
	c->Message(Chat::White, "Use #guildapprove <request ID> <guild ID> or #guildreject <request ID> <guild ID>.");
}

namespace {
uint32 ParseGuildReviewID(std::string_view argument)
{
	uint32 id = 0;
	const auto* end = argument.data() + argument.size();
	const auto parsed = std::from_chars(argument.data(), end, id);
	return parsed.ec == std::errc{} && parsed.ptr == end ? id : 0;
}

void ReviewGuildCreation(Client* c, const Seperator* sep, bool approve)
{
	if (c->Admin() < AccountStatus::GMAdmin) {
		c->Message(Chat::Red, "Only a GM administrator can review guild creation requests.");
		return;
	}
	const auto request_id = ParseGuildReviewID(sep->arg[1]);
	const auto guild_id = ParseGuildReviewID(sep->arg[2]);
	if (request_id == 0 || guild_id < 2 || guild_id == GUILD_NONE || sep->arg[3][0]) {
		c->Message(Chat::White, "Usage: %s <request ID> <guild ID>", approve ? "#guildapprove" : "#guildreject");
		return;
	}

	std::string message;
	const bool reviewed = guild_mgr.ReviewPlayerGuildCreation(
		request_id, guild_id, c->CharacterID(), c->AccountID(), approve, message);
	c->Message(reviewed ? Chat::White : Chat::Red, "%s", message.c_str());
}
}

void command_guildapprove(Client* c, const Seperator* sep)
{
	ReviewGuildCreation(c, sep, true);
}

void command_guildreject(Client* c, const Seperator* sep)
{
	ReviewGuildCreation(c, sep, false);
}

void command_guilddisband(Client* c, const Seperator* sep)
{
	c->Message(Chat::Red, "%s", GuildDisbandPetitionNotice);
	if (!c->IsInAGuild() || c->GuildID() == 1 ||
	    !guild_mgr.IsGuildLeader(c->GuildID(), c->CharacterID())) {
		c->Message(Chat::Red, "Only the guild leader can disband a player guild.");
		return;
	}
	if (!Strings::EqualFold(sep->arg[1], "confirm") || sep->arg[2][0]) {
		c->Message(Chat::White, "After opening your Discord petition, use #guilddisband confirm to queue the request.");
		return;
	}

	std::string message;
	const bool queued = guild_mgr.ChangePlayerGuild(
		c->CharacterID(), c->AccountID(), c->GetIP(), "", c->GuildID(), message);
	c->Message(queued ? Chat::White : Chat::Red, "%s", message.c_str());
	if (queued) {
		worldserver.SendEmoteMessage(0, 0, static_cast<uint8>(AccountStatus::GMAdmin), Chat::Yellow,
			"%s requested disbanding guild %u. Use #guilddisbandreview list.", c->GetName(), c->GuildID());
	}
}

void command_guilddisbandreview(Client* c, const Seperator* sep)
{
	if (c->Admin() < AccountStatus::GMAdmin) {
		c->Message(Chat::Red, "Only a GM administrator can review guild disband requests.");
		return;
	}
	if (Strings::EqualFold(sep->arg[1], "list") && !sep->arg[2][0]) {
		if (!guild_mgr.ExpirePendingGuildRequests()) {
			c->Message(Chat::Red, "Unable to refresh the guild disband queue. Please try again.");
			return;
		}
		auto result = database.QueryDatabase(std::string(
			"SELECT r.id, r.guild_id, COALESCE(g.name, '[missing guild]'), "
			"COALESCE(ch.name, '[missing character]'), FROM_UNIXTIME(r.requested_at), "
			"member_char.name, member_guild.name "
			"FROM (SELECT id, guild_id, character_id, account_id, requested_at FROM guild_disband_requests "
			"      WHERE status = 'pending' ORDER BY id LIMIT 30) r "
			"LEFT JOIN guilds g ON g.id = r.guild_id "
			"LEFT JOIN character_data ch ON ch.id = r.character_id "
			"LEFT JOIN (character_data member_char "
			"           JOIN guild_members gm ON gm.char_id = member_char.id "
			"           JOIN guilds member_guild ON member_guild.id = gm.guild_id) "
			"       ON member_char.account_id = r.account_id AND member_char.is_deleted = 0 "
			"ORDER BY r.id, member_char.name, member_char.id"), false);
		if (!result.Success()) {
			c->Message(Chat::Red, "Unable to read the guild disband queue.");
			return;
		}
		if (result.RowCount() == 0) {
			c->Message(Chat::White, "There are no pending guild disband requests.");
			return;
		}
		std::string current_request;
		for (auto row : result) {
			if (current_request != row[0]) {
				current_request = row[0];
				c->Message(Chat::White, "#%s | Guild %s (%s) | Requested by %s | %s",
					row[0], row[2], row[1], row[3], row[4]);
			}
			if (row[5]) {
				c->Message(Chat::White, "  %s | %s", row[5], row[6]);
			} else {
				c->Message(Chat::White, "  No guilded characters on the requesting account.");
			}
		}
		return;
	}

	const bool approve = Strings::EqualFold(sep->arg[1], "approve");
	const bool reject = Strings::EqualFold(sep->arg[1], "reject");
	const auto id = Strings::ToUnsignedInt(sep->arg[2]);
	if ((!approve && !reject) || !sep->IsNumber(2) || id == 0 || sep->arg[3][0]) {
		c->Message(Chat::White, "Usage: #guilddisbandreview list | approve [request ID] | reject [request ID]");
		return;
	}

	std::string message;
	const bool reviewed = guild_mgr.ReviewPlayerGuildDisband(id, c->CharacterID(), c->AccountID(), approve, message);
	c->Message(reviewed ? Chat::White : Chat::Red, "%s", message.c_str());
}
