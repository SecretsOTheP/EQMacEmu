#include "../client.h"
#include "../worldserver.h"
#include "../../common/guild_lifecycle_lock.h"

extern WorldServer worldserver;

#include "../guild_mgr.h"
#include "../doors.h"

#include <algorithm>
#include <charconv>

// Persist the same emergency value in every existing ruleset, including the world default.
// A normal global rule reload updates all running zones. No restart or data reset is needed.
static void SetGuildEmergencySwitch(Client* c, const char* mode, const char* rule, const char* label, const char* usage)
{
	if (c->Admin() < AccountStatus::GMAdmin) {
		c->Message(Chat::Red, "Only a GM administrator (status 100+) can change this setting.");
		return;
	}
	const bool enabled = !strcasecmp(mode, "on");
	if (!enabled && strcasecmp(mode, "off")) {
		c->Message(Chat::White, "%s", usage);
		return;
	}
	// Serialize with guild deletion so a successful auto-off cannot race an in-flight disband.
	GuildLifecycleLock lifecycle_lock(database);
	if (!lifecycle_lock) {
		c->Message(Chat::Red, "Guild lifecycle is busy. Retry the emergency command.");
		return;
	}
	const char* value = enabled ? "true" : "false";
	auto saved = database.QueryDatabase(fmt::format(
		"INSERT INTO rule_values (ruleset_id, rule_name, rule_value, notes) "
		"SELECT ruleset_id, '{}', '{}', 'Realm-wide GM emergency switch' FROM rule_sets "
		"ON DUPLICATE KEY UPDATE rule_value = VALUES(rule_value)", rule, value));
	if (!saved.Success() || !RuleManager::Instance()->SetRule(rule, value, nullptr, false, true)) {
		c->Message(Chat::Red, "Could not save the emergency setting.");
		return;
	}
	LogGuilds("[{}]: Realm emergency rule [{}] = [{}]", c->GetName(), rule, value);
	if (!worldserver.Connected()) {
		c->Message(Chat::Red, "%s saved %s, but world is disconnected. Repeat the command once it reconnects.", label, enabled ? "ON" : "OFF");
		return;
	}
	auto packet = new ServerPacket(ServerOP_ReloadRules, 0);
	worldserver.SendPacket(packet);
	safe_delete(packet);
	c->Message(Chat::Yellow, "%s is now %s realm-wide.", label, enabled ? "ON" : "OFF");
}

void command_lootlock(Client* c, const Seperator* sep)
{
	if (sep->argnum != 1) {
		c->Message(Chat::White, "Usage: #lootlock on|off - Raid loot lockout enforcement.");
		return;
	}
	SetGuildEmergencySwitch(c, sep->arg[1], "Quarm:EnableRaidLootLockoutEnforcement",
		"Raid loot lockout enforcement", "Usage: #lootlock on|off");
}

void command_guild(Client* c, const Seperator* sep)
{
	const auto arguments = sep->argnum;
	if (!arguments) {
		SendGuildSubCommands(c);
		return;
	}

	auto t = c;
	if (c->GetTarget() && c->GetTarget()->IsClient()) {
		t = c->GetTarget()->CastToClient();
	}

	bool is_activity_toggle = !strcasecmp(sep->arg[1], "activity");
	bool is_auto_toggle = !strcasecmp(sep->arg[1], "auto");
	if (is_activity_toggle || is_auto_toggle) {
		if (arguments != 2) {
			c->Message(Chat::White, "Usage: #guild %s on|off", is_activity_toggle ? "activity" : "auto");
			return;
		}
		if (is_activity_toggle) {
			SetGuildEmergencySwitch(c, sep->arg[2], "Quarm:EnableGuildActivityGate",
				"Minimum guild activity enforcement", "Usage: #guild activity on|off");
		} else {
			SetGuildEmergencySwitch(c, sep->arg[2], "Quarm:EnableGuildAutomaticAbandonment",
				"Automatic guild abandonment", "Usage: #guild auto on|off");
		}
		return;
	}
	bool is_abandonment = !strcasecmp(sep->arg[1], "abandonment");
	bool is_create = !strcasecmp(sep->arg[1], "create");
	bool is_delete = !strcasecmp(sep->arg[1], "delete");
	bool is_help = !strcasecmp(sep->arg[1], "help");
	bool is_info = !strcasecmp(sep->arg[1], "info");
	bool is_list = !strcasecmp(sep->arg[1], "list");
	bool is_rename = !strcasecmp(sep->arg[1], "rename");
	bool is_roster = !strcasecmp(sep->arg[1], "roster");
	bool is_search = !strcasecmp(sep->arg[1], "search");
	bool is_setraidenabled = !strcasecmp(sep->arg[1], "setraidenabled");
	// "#guild set leader ..." is the leader change; any other "#guild set ..." moves a character.
	bool is_set_leader = !strcasecmp(sep->arg[1], "set") && !strcasecmp(sep->arg[2], "leader");
	bool is_set = !strcasecmp(sep->arg[1], "set") && !is_set_leader;
	bool is_set_rank = !strcasecmp(sep->arg[1], "setrank");
	bool is_status = !strcasecmp(sep->arg[1], "status");
	if (
		!is_abandonment &&
		!is_create &&
		!is_delete &&
		!is_help &&
		!is_info &&
		!is_list &&
		!is_rename &&
		!is_roster &&
		!is_search &&
		!is_set &&
		!is_set_leader &&
		!is_set_rank &&
		!is_status &&
		!is_setraidenabled
		) {
		SendGuildSubCommands(c);
		return;
	}

	if (is_abandonment) {
		if (c->Admin() < AccountStatus::GMAdmin) {
			c->Message(Chat::White, "Only a GM administrator can manage guild inactivity timers.");
			return;
		}
		if (arguments != 3 || !sep->IsNumber(2)) {
			c->Message(Chat::White, "Usage: #guild abandonment [Guild ID] [on|off|status]");
			return;
		}
		const std::string_view input(sep->arg[2]);
		uint32 guild_id = 0;
		const auto parsed = std::from_chars(input.data(), input.data() + input.size(), guild_id);
		if (parsed.ec != std::errc{} || parsed.ptr != input.data() + input.size()) {
			c->Message(Chat::Red, "Invalid guild ID.");
			return;
		}
		std::string mode = sep->arg[3];
		std::transform(mode.begin(), mode.end(), mode.begin(), [](unsigned char ch) {
			return static_cast<char>(std::tolower(ch));
		});
		std::string message;
		const bool changed = guild_mgr.StaffSetGuildAbandonment(guild_id, c->CharacterID(), c->AccountID(), mode, message);
		LogGuilds("[{}]: Guild abandonment [{}] for guild [{}]: [{}]", c->GetName(), mode, guild_id, message);
		c->Message(changed ? Chat::White : Chat::Red, "%s", message.c_str());
	}
	else if (is_create) {
		if (arguments < 3) {
			c->Message(Chat::White, "Usage: #guild create [Character ID|Character Name] [Guild Name]");
		}
		else {
			auto leader_id = (
				sep->IsNumber(2) ?
				std::stoul(sep->arg[2]) :
				database.GetCharacterID(sep->arg[2])
				);
			auto leader_name = database.GetCharNameByID(leader_id);
			if (!leader_id || leader_name.empty()) {
				c->Message(
					Chat::White,
					fmt::format(
						"Character ID {} could not be found.",
						leader_id
					).c_str()
				);
				return;
			}

			auto guild_id = guild_mgr.FindGuildByLeader(leader_id);
			if (guild_id != GUILD_NONE) {
				c->Message(
					Chat::White,
					fmt::format(
						"{} ({}) is already the leader of {} ({}).",
						leader_name,
						leader_id,
						guild_mgr.GetGuildNameByID(guild_id),
						guild_id
					).c_str()
				);
			}
			else {
				if (c->Admin() < minStatusToEditOtherGuilds) {
					c->Message(Chat::White, "You cannot edit other peoples' guilds.");
					return;
				}

				auto guild_name = sep->argplus[3];
				auto guild_id = guild_mgr.CreateGuild(sep->argplus[3], leader_id);

				LogGuilds(
					"[{}]: Creating guild [{}] with leader [{}] with GM command. It was given id [{}]",
					c->GetName(),
					guild_name,
					leader_id,
					guild_id
				);

				if (guild_id == GUILD_NONE) {
					c->Message(Chat::White, "Guild creation failed.");
				}
				else {
					c->Message(
						Chat::White,
						fmt::format(
							"Guild Created | Name: {} ({}) Leader: {} ({})",
							guild_name,
							guild_id,
							leader_name,
							leader_id
						).c_str()
					);

					if (!guild_mgr.SetGuild(leader_id, guild_id, GUILD_LEADER)) {
						c->Message(
							Chat::White,
							fmt::format(
								"Unable to put {} ({}) in to {} ({}) in the database.",
								leader_name,
								leader_id,
								guild_name,
								guild_id
							).c_str()
						);

						c->Message(Chat::White, "Note: Run #guild set to resolve this.");
					}
				}
			}
		}
	}
	else if (is_delete) {
		// Leaders disband through #guilddisband and #guilddisbandreview. This is the staff path for
		// a petition the leader cannot complete in game, or for a guild with no active leader.
		if (c->Admin() < AccountStatus::GMAdmin) {
			c->Message(Chat::White, "Only a GM administrator can disband a guild.");
			return;
		}
		if (arguments < 3 || !sep->IsNumber(2)) {
			c->Message(Chat::White, "Usage: #guild delete [Guild ID] [Petition or reason]");
			c->Message(Chat::White, "Leader requests: #guilddisbandreview list");
			return;
		}
		const auto guild_id = static_cast<uint32>(std::stoul(sep->arg[2]));
		std::string message;
		const bool disbanded = guild_mgr.StaffDisbandGuild(
			guild_id, c->CharacterID(), c->AccountID(), sep->argplus[3], message);
		LogGuilds("[{}]: Staff disband of guild [{}]: [{}]", c->GetName(), guild_id, message);
		c->Message(disbanded ? Chat::White : Chat::Red, "%s", message.c_str());
	}
	else if (is_help) {
		SendGuildSubCommands(c);
	}
	else if (is_info) {
		if (arguments != 2 && c->IsInAGuild()) {
			if (c->Admin() >= minStatusToEditOtherGuilds) {
				c->Message(Chat::White, "#guild info [Guild ID]");
			}
			else {
				c->Message(Chat::White, "You cannot edit other peoples' guilds.");
			}
		}
		else {
			auto guild_id = GUILD_NONE;
			if (arguments != 2 || !sep->IsNumber(2)) {
				guild_id = c->GuildID();
			}
			else if (c->Admin() >= minStatusToEditOtherGuilds) {
				guild_id = std::stoul(sep->arg[2]);
			}

			if (guild_id != GUILD_NONE) {
				guild_mgr.DescribeGuild(c, guild_id);
			}
		}
	}
	else if (is_list) {
		if (c->Admin() < minStatusToEditOtherGuilds) {
			c->Message(Chat::White, "You cannot edit other peoples' guilds.");
			return;
		}

		guild_mgr.ListGuilds(c, std::string());
	}
	else if (is_rename) {
		if (!sep->IsNumber(2)) {
			c->Message(Chat::White, "Usage: #guild rename [Guild ID] [New Guild Name]");
		}
		else {
			auto guild_id = std::stoul(sep->arg[2]);
			if (!guild_mgr.GuildExists(guild_id)) {
				c->Message(
					Chat::White,
					fmt::format(
						"Guild ID {} could not be found.",
						guild_id
					).c_str()
				);
				return;
			}

			if (c->Admin() < minStatusToEditOtherGuilds) {
				if (c->GuildID() != guild_id) {
					c->Message(Chat::White, "You cannot edit other peoples' guilds.");
					return;
				}
				else if (!guild_mgr.CheckGMStatus(guild_id, c->Admin())) {
					c->Message(Chat::White, "You cannot edit your current guild, your status is not high enough.");
					return;
				}
			}

			auto new_guild_name = sep->argplus[3];
			LogGuilds(
				"[{}]: Renaming guild [{}] ([{}]) to [{}] with GM command",
				c->GetName(),
				guild_mgr.GetGuildNameByID(guild_id),
				guild_id,
				new_guild_name
			);

			c->Message(
				Chat::White,
				fmt::format(
					"Guild {} Renamed | Name: {} ({})",
					guild_mgr.RenameGuild(guild_id, new_guild_name) ? "Successfully" : "Unsuccessfully",
					new_guild_name,
					guild_id
				).c_str()
			);
		}
	}
	else if (is_roster) {
		if (arguments != 2 || !sep->IsNumber(2)) {
			c->Message(Chat::White, "Usage: #guild roster [Guild ID]");
			return;
		}

		if (c->Admin() < minStatusToEditOtherGuilds) {
			c->Message(Chat::White, "You cannot view other guild rosters.");
			return;
		}

		auto guild_id = static_cast<uint32>(std::stoul(sep->arg[2]));
		if (!guild_mgr.GuildExists(guild_id)) {
			c->Message(Chat::White, fmt::format("Guild ID {} could not be found.", guild_id).c_str());
			return;
		}

		std::vector<CharGuildInfo*> members;
		if (!guild_mgr.GetEntireGuild(guild_id, members)) {
			c->Message(Chat::White, fmt::format("Unable to retrieve the roster for guild ID {}.", guild_id).c_str());
			return;
		}

		std::sort(
			members.begin(),
			members.end(),
			[](const auto* left, const auto* right) { return left->char_name < right->char_name; }
		);

		c->Message(
			Chat::White,
			fmt::format(
				"Guild Roster | {} ({}) | {} member{}",
				guild_mgr.GetGuildNameByID(guild_id),
				guild_id,
				members.size(),
				members.size() == 1 ? "" : "s"
			).c_str()
		);

		for (const auto* member : members) {
			auto rank_name = guild_mgr.GetGuildRankName(guild_id, member->rank);
			c->Message(
				Chat::White,
				fmt::format(
					"{} | {} | {} | Level {}",
					member->char_name,
					rank_name.empty() ? "Nameless" : rank_name,
					GetClassIDName(member->class_),
					member->level
				).c_str()
			);
		}

		for (auto* member : members) {
			delete member;
		}
	}
	else if (is_search) {
		if (Strings::IsNumber(sep->arg[2])) {
			const auto guild_id = std::stoul(sep->arg[2]);

			guild_mgr.ListGuilds(c, guild_id);
		}
		else {
			const std::string search_criteria = sep->argplus[2];

			guild_mgr.ListGuilds(c, search_criteria);
		}
	}
	else if (is_setraidenabled) {

		if (
			arguments != 3 ||
			!sep->IsNumber(3)
			) {
			c->Message(Chat::White, "#guild setraidenabled [Guild ID] [Value]");
			return;
		}

		auto guild_id = (
			sep->IsNumber(2) ?
			std::stoul(sep->arg[2]) : GUILD_NONE
			);

		uint8 value = sep->IsNumber(3) ? std::stoul(sep->arg[3]) : false;
		if (!guild_id) {
			guild_id = GUILD_NONE;
		}
		else if (!guild_mgr.GuildExists(guild_id)) {
			c->Message(
				Chat::White,
				fmt::format(
					"Guild ID {} could not be found.",
					guild_id
				).c_str()
			);
			return;
		}

		if (c->Admin() < minStatusToEditOtherGuilds && guild_id != c->GuildID()) {
			c->Message(Chat::White, "You cannot edit other peoples' guilds.");
			return;
		}

		if(guild_id != GUILD_NONE)
		{
			guild_mgr.SetGuildRaidEnabled(guild_id, value);
		}
	}
	else if (is_set) {
		if (
			arguments != 3 ||
			!sep->IsNumber(3)
			) {
			c->Message(Chat::White, "#guild set [Character ID|Character Name] [Guild ID] (Guild ID 0 is Guildless)");
			return;
		}
		else {
			auto guild_id = std::stoul(sep->arg[3]);
			if (!guild_id) {
				guild_id = GUILD_NONE;
			}
			else if (!guild_mgr.GuildExists(guild_id)) {
				c->Message(
					Chat::White,
					fmt::format(
						"Guild ID {} could not be found.",
						guild_id
					).c_str()
				);
				return;
			}

			auto character_id = (
				sep->IsNumber(2) ?
				std::stoul(sep->arg[2]) :
				database.GetCharacterID(sep->arg[2])
				);
			auto character_name = database.GetCharNameByID(character_id);
			if (!character_id || character_name.empty()) {
				c->Message(
					Chat::White,
					fmt::format(
						"Character ID {} could not be found.",
						character_id
					).c_str()
				);
				return;
			}

			if (c->Admin() < minStatusToEditOtherGuilds && guild_id != c->GuildID()) {
				c->Message(Chat::White, "You cannot edit other peoples' guilds.");
				return;
			}

			if (const auto led_guild = guild_mgr.FindGuildByLeader(character_id); led_guild != GUILD_NONE) {
				c->Message(Chat::White, fmt::format(
					"{} leads {} ({}). Use #guild set leader or #guild delete first.",
					character_name, guild_mgr.GetGuildNameByID(led_guild), led_guild).c_str());
				return;
			}

			if (!guild_id || guild_id == GUILD_NONE) {
				LogGuilds(
					"[{}]: Removing [{}] ([{}]) from guild with GM command",
					c->GetName(),
					character_name,
					character_id
				);
			}
			else {
				LogGuilds(
					"[{}]: Putting [{}] ([{}]) into guild [{}] ([{}]) with GM command",
					c->GetName(),
					character_name,
					character_id,
					guild_mgr.GetGuildNameByID(guild_id),
					guild_id
				);
			}

			if (guild_id && guild_id != GUILD_NONE) {
				c->Message(
					Chat::White,
					fmt::format(
						"{} ({}) has {} put into {} ({}).",
						character_name,
						character_id,
						guild_mgr.SetGuild(character_id, guild_id, GUILD_MEMBER) ? "been" : "failed to be",
						guild_mgr.GetGuildNameByID(guild_id),
						guild_id
					).c_str()
				);
			}
			else {
				c->Message(
					Chat::White,
					fmt::format(
						"{} ({}) {} guildless.",
						character_name,
						character_id,
						guild_mgr.SetGuild(character_id, GUILD_NONE, GUILD_MEMBER) ? "is now" : "could not be made"
					).c_str()
				);
			}
		}
	}
	else if (is_set_leader) {
		if (c->Admin() < AccountStatus::GMAdmin) {
			c->Message(Chat::White, "Only a Gamemaster can change guild ownership.");
			return;
		}
		if (arguments < 5 || !sep->IsNumber(3)) {
			c->Message(Chat::White, "Usage: #guild set leader [Guild ID] [Character ID|Character Name] [Petition or reason]");
			return;
		}
		const auto guild_id = static_cast<uint32>(std::stoul(sep->arg[3]));
		const auto leader_id = static_cast<uint32>(
			sep->IsNumber(4) ? std::stoul(sep->arg[4]) : database.GetCharacterID(sep->arg[4]));
		if (!leader_id) {
			c->Message(Chat::White, fmt::format("Character {} could not be found.", sep->arg[4]).c_str());
			return;
		}
		std::string message;
		const bool changed = guild_mgr.StaffSetGuildLeader(
			guild_id, leader_id, c->CharacterID(), c->AccountID(), sep->argplus[5], message);
		LogGuilds("[{}]: Staff leader change for guild [{}] to [{}]: [{}]", c->GetName(), guild_id, leader_id, message);
		c->Message(changed ? Chat::White : Chat::Red, "%s", message.c_str());
	}
	else if (is_set_rank) {

		if (arguments != 3 || !sep->IsNumber(3)) {
			c->Message(Chat::White, "Usage: #guild setrank [Character ID|Character Name] [Rank]");
			return;
		}

		const std::string_view rank_input(sep->arg[3]);
		const auto* end = rank_input.data() + rank_input.size();
		uint32 rank = 0;
		const auto parsed = std::from_chars(rank_input.data(), end, rank);
		if (parsed.ec != std::errc{} || parsed.ptr != end || rank > GUILD_MAX_RANK) {
			c->Message(Chat::White, "Guild ranks are from 0 to %u.", static_cast<unsigned int>(GUILD_MAX_RANK));
			return;
		}
		if (rank == GUILD_LEADER && c->Admin() < AccountStatus::GMAdmin) {
			c->Message(Chat::White, "Only a GM administrator can grant the Leader rank.");
		}
		else {
			auto character_id = (
				sep->IsNumber(2) ?
				std::stoul(sep->arg[2]) :
				database.GetCharacterID(sep->arg[2])
				);
			auto character_name = database.GetCharNameByID(character_id);
			if (!character_id || character_name.empty()) {
				c->Message(
					Chat::White,
					fmt::format(
						"Character ID {} could not be found.",
						character_id
					).c_str()
				);
				return;
			}

			if (!guild_mgr.IsCharacterInGuild(character_id)) {
				c->Message(
					Chat::White,
					fmt::format(
						"{} ({}) is not in a guild.",
						character_name,
						character_id
					).c_str()
				);
				return;
			}

			if (c->Admin() < minStatusToEditOtherGuilds && character_id != c->CharacterID()) {
				c->Message(Chat::White, "You cannot edit other peoples' guilds.");
				return;
			}

			if (guild_mgr.FindGuildByLeader(character_id) != GUILD_NONE) {
				c->Message(Chat::White, "Use #guild set leader to give the guild a new leader first.");
				return;
			}

			LogGuilds(
				"[{}]: Setting [{}] ([{}])'s guild rank to [{}] with GM command",
				c->GetName(),
				sep->arg[2],
				character_id,
				rank
			);

			c->Message(
				Chat::White,
				fmt::format(
					"{} ({}) has {} to rank {} ({}).",
					character_name,
					character_id,
					guild_mgr.SetGuildRank(character_id, rank) ? "been set" : "failed to be set",
					!guild_mgr.GetGuildRankName(guild_mgr.GetGuildIDByCharacterID(character_id), rank).empty() ? guild_mgr.GetGuildRankName(guild_mgr.GetGuildIDByCharacterID(character_id), rank) : "Nameless",
					rank
				).c_str()
			);
		}
	}
	else if (is_status) {
		auto client = (
			t ?
			t :
			(
				arguments == 2 ?
				entity_list.GetClientByName(sep->arg[2]) :
				c
				)
			);
		if (!client) {
			c->Message(Chat::White, "You must target someone or specify a character name.");
		}
		else if (c->Admin() < minStatusToEditOtherGuilds && client->GuildID() != c->GuildID()) {
			c->Message(Chat::White, "You cannot edit other peoples' guilds.");
		}
		else {
			if (!client->IsInAGuild()) {
				c->Message(
					Chat::White,
					fmt::format(
						"{} {} not in a guild.",
						c->GetTargetDescription(client, TargetDescriptionType::UCYou),
						c == t ? "are" : "is"
					).c_str()
				);
			}
			else if (guild_mgr.IsGuildLeader(client->GuildID(), client->CharacterID())) {
				c->Message(
					Chat::White,
					fmt::format(
						"{} {} the leader of {}.",
						c->GetTargetDescription(client, TargetDescriptionType::UCYou),
						c == t ? "are" : "is",
						guild_mgr.GetGuildNameByID(client->GuildID())
					).c_str()
				);
			}
			else {
				c->Message(
					Chat::White,
					fmt::format(
						"{} {} a(n) {} of {}.",
						c->GetTargetDescription(client, TargetDescriptionType::UCYou),
						c == t ? "are" : "is",
						guild_mgr.GetRankName(client->GuildID(), client->GuildRank()),
						guild_mgr.GetGuildNameByID(client->GuildID())
					).c_str()
				);
			}
		}
	}
}

void SendGuildSubCommands(Client* c)
{
	c->Message(Chat::White, "#guild create [Character ID|Character Name] [Guild Name]");
	if (c->Admin() >= AccountStatus::GMAdmin) {
		c->Message(Chat::White, "#guild abandonment [Guild ID] [on|off|status]");
		c->Message(Chat::White, "#guild activity on|off - Enforce or suspend minimum activity for private instances.");
		c->Message(Chat::White, "#guild auto on|off - Enable or suspend GM-armed automatic guild abandonment realm-wide.");
	}
	c->Message(Chat::White, "#guild delete [Guild ID] [Petition or reason] - Staff disband");
	c->Message(Chat::White, "#guild help");
	c->Message(Chat::White, "#guild info [Guild ID]");
	c->Message(Chat::White, "#guild list");
	c->Message(Chat::White, "#guild rename [Guild ID] [New Name]");
	c->Message(Chat::White, "#guild roster [Guild ID]");
	c->Message(Chat::White, "#guild search [Search Criteria]");
	c->Message(Chat::White, "#guild set [Character ID|Character Name] [Guild ID] (Guild ID 0 is Guildless)");
	c->Message(Chat::White, "#guild set leader [Guild ID] [Character ID|Character Name] [Petition or reason]");
	c->Message(Chat::White, "#guild setrank [Character ID|Character Name] [Rank]");
	c->Message(Chat::White, "#guild status [Character ID|Character Name]");
}
