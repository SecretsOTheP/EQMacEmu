/*	EQEMu: Everquest Server Emulator
	Copyright (C) 2001-2006 EQEMu Development Team (http://eqemulator.net)

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation; version 2 of the License.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY except by those people which sell it, which
	are required to give you total support for your newly bought product;
	without even the implied warranty of MERCHANTABILITY or FITNESS FOR
	A PARTICULAR PURPOSE. See the GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program; if not, write to the Free Software
	Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
*/

#include "global_define.h"
#include "guild_base.h"
#include "guild_policy.h"
#include "database.h"
#include "name_filter.h"
#include "rulesys.h"

//#include "misc_functions.h"
#include "strings.h"
#include "guild_lifecycle_lock.h"
#include <algorithm>
#include <ctime>
#include <array>
#include <cstdlib>
#include <set>
#include <cstring>
#include "eq_packet_structs.h"
#include "emu_constants.h"

namespace {
constexpr uint32 GuildSlotWarningThreshold = 25;

bool QueueGuildSlotWarning(Database& database, uint32 available_slots)
{
	constexpr const char* key = "guild_capacity_last_reported";
	auto last = database.QueryDatabase(fmt::format(
		"SELECT value FROM data_buckets WHERE `key` = '{}' LIMIT 1", key), false);
	if (!last.Success()) {
		return false;
	}
	if (available_slots > GuildSlotWarningThreshold) {
		return last.RowCount() == 0 || database.QueryDatabase(fmt::format(
			"DELETE FROM data_buckets WHERE `key` = '{}'", key), false).Success();
	}
	if (last.RowCount() != 0 && (*last.begin())[0] &&
		Strings::ToUnsignedInt((*last.begin())[0]) == available_slots) {
		return true;
	}
	return database.QueryDatabase(fmt::format(
		"INSERT INTO guild_slot_warnings (available_slots) VALUES ({})", available_slots), false).Success() &&
		database.QueryDatabase(fmt::format("DELETE FROM data_buckets WHERE `key` = '{}'", key), false).Success() &&
		database.QueryDatabase(fmt::format(
			"INSERT INTO data_buckets (`key`, value, expires) VALUES ('{}', '{}', 0)", key, available_slots), false).Success();
}

// Quarm provisions forum_name on linked game accounts. Use the numeric ID
// only when one side lacks a name, so older account rows can still match.
std::string ForumLinkCondition(const char* alias, int forum_id, const std::string& escaped_name)
{
	return fmt::format(
		"((NULLIF('{2}', '') IS NOT NULL AND LOWER(TRIM({0}.forum_name)) = '{2}') OR "
		"({1} > 0 AND {0}.forum_id = {1} AND ('{2}' = '' OR TRIM({0}.forum_name) = '')))",
		alias, forum_id, escaped_name);
}

class GuildChangeTransaction {
public:
	explicit GuildChangeTransaction(Database& database) : database(database), lock(database)
	{
		active = lock && database.QueryDatabase(std::string("START TRANSACTION"), false).Success();
	}

	~GuildChangeTransaction()
	{
		if (active) {
			database.QueryDatabase(std::string("ROLLBACK"), false);
		}
	}

	explicit operator bool() const { return active; }

	bool Commit()
	{
		if (!active || !database.QueryDatabase(std::string("COMMIT"), false).Success()) {
			return false;
		}
		active = false;
		return true;
	}

private:
	Database& database;
	GuildLifecycleLock lock;
	bool active = false;
};

// Accounts on the same forum identity, using the same rules as ForumLinkCondition.
std::string LinkedAccountsCondition(const char* left, const char* right)
{
	return fmt::format(
		"({0}.id = {1}.id OR "
		"(NULLIF(TRIM({0}.forum_name), '') IS NOT NULL AND LOWER(TRIM({1}.forum_name)) = LOWER(TRIM({0}.forum_name))) OR "
		"({0}.forum_id > 0 AND {1}.forum_id = {0}.forum_id AND (TRIM({0}.forum_name) = '' OR TRIM({1}.forum_name) = '')))",
		left, right);
}

bool CheckGuildDisbandAssignment(Database& database, uint32 guild_id, std::string& message)
{
	auto forced = database.QueryDatabase(fmt::format(
		"SELECT COUNT(*) FROM account WHERE force_guild_id = {}", guild_id), false);
	if (!forced.Success() || forced.RowCount() != 1) {
		return false;
	}
	if (Strings::ToUnsignedInt((*forced.begin())[0]) != 0) {
		message = fmt::format("Guild {} is server-assigned to {} account(s). Clear account.force_guild_id first.",
			guild_id, (*forced.begin())[0]);
		return false;
	}
	return true;
}

bool StaffReviewerIsAdmin(Database& database, uint32 character_id, uint32 account_id)
{
	auto reviewer = database.QueryDatabase(fmt::format(
		"SELECT 1 FROM account a JOIN character_data c ON c.account_id = a.id "
		"WHERE a.id = {} AND c.id = {} AND a.status >= {} AND c.is_deleted = 0",
		account_id, character_id, static_cast<int>(AccountStatus::GMAdmin)), false);
	return reviewer.Success() && reviewer.RowCount() == 1;
}

// A deleted guild's ID is reused. Move its corpses and saved characters out of its
// instances (same zone and position, open world) and drop every per-ID record, so a
// new guild that receives the ID starts clean. Safe to run more than once.
// Keep this list in step with quest scripts that key data on the zone guild ID.
bool PurgeGuildIdState(Database& database, uint32 guild_id)
{
	if (guild_id <= 1 || guild_id == GUILD_NONE) {
		return false;
	}
	const auto query = [&database](const std::string& sql) { return database.QueryDatabase(sql, false).Success(); };
	return
		query(fmt::format("UPDATE character_corpses SET zone_guild_id = {} WHERE zone_guild_id = {}", GUILD_NONE, guild_id)) &&
		query(fmt::format("UPDATE character_data SET e_zone_guild_id = {} WHERE e_zone_guild_id = {}", GUILD_NONE, guild_id)) &&
		query(fmt::format("DELETE FROM respawn_times WHERE guild_id = {}", guild_id)) &&
		query(fmt::format(
			"DELETE FROM data_buckets WHERE `key` IN ('guild_instance_respawns:{0}', 'poair-trash-reset-{0}', "
			"'poair-castellan-progress-{0}', 'bertox-recovery-v1-{0}', 'rathe-recovery-v1-{0}', "
			"'fennin-recovery-v1-{0}', 'rallos-recovery-v3-{0}', 'coirnav-recovery-v1-{0}', "
			"'coirnav-trace-{0}', 'coirnav-last-fault-{0}') "
			"OR `key` LIKE 'poair-ring-v1-%-{0}' OR `key` LIKE 'poair-ring-v1-%-{0}-trash'", guild_id)) &&
		// Invalidate character bindings before removing their authoritative timeline owner.
		query(fmt::format(
			"DELETE binding_rows FROM quest_globals binding_rows "
			"JOIN quest_globals binding ON binding.charid = binding_rows.charid AND binding.npcid = 0 "
			"AND binding.zoneid = 0 AND binding.name = 'time_instance' "
			"JOIN quest_globals owner ON owner.charid = 0 AND owner.npcid = 223077 AND owner.zoneid = 223 "
			"AND owner.name = CONCAT('time_guild_', binding.value) AND owner.value = '{0}' "
			"WHERE binding_rows.charid > 0 AND binding_rows.npcid = 0 AND binding_rows.zoneid = 0 "
			"AND binding_rows.name IN ('time_instance', 'time_instance_guild', 'time_instance_generation')", guild_id)) &&
		query(fmt::format(
			"DELETE state_rows FROM quest_globals state_rows "
			"JOIN quest_globals owner ON owner.charid = 0 AND owner.npcid = 223077 AND owner.zoneid = 223 "
			"AND owner.name LIKE 'time!_guild!_%' ESCAPE '!' AND owner.value = '{0}' "
			"WHERE state_rows.charid = 0 AND state_rows.npcid = 223077 AND state_rows.zoneid = 223 "
			"AND state_rows.name IN (owner.name, CONCAT('time_kills_', SUBSTRING(owner.name, 12)), "
			"CONCAT('time_timers_', SUBSTRING(owner.name, 12)), CONCAT('time_generation_', SUBSTRING(owner.name, 12)), "
			"CONCAT('time_expires_', SUBSTRING(owner.name, 12)), CONCAT('time_cycle_', SUBSTRING(owner.name, 12)), "
			"CONCAT('time_p1_lockout_', SUBSTRING(owner.name, 12)), CONCAT('time_p3_checkpoint_', SUBSTRING(owner.name, 12)))", guild_id)) &&
		query(fmt::format(
			"DELETE FROM quest_globals WHERE name IN ('time_quarm_helper_{0}', 'keeper{0}')", guild_id)) &&
		// Pending "you lead this guild" notices would otherwise show the next guild's name.
		query(fmt::format("DELETE FROM guild_leader_delete_blocks WHERE guild_id = {}", guild_id)) &&
		// A reused ID must earn its own activity status and kill history.
		query(fmt::format("DELETE FROM guild_activity_status WHERE guild_id = {}", guild_id)) &&
		query(fmt::format("DELETE FROM guild_instance_boss_kills WHERE guild_id = {}", guild_id));
}

// These tables may be MyISAM. Wait until guild deletion has committed and
// its instances have stopped before touching their remaining state.
bool PurgeRetiredGuildNonTransactionalState(Database& database, uint32 guild_id)
{
	return database.QueryDatabase(fmt::format(
		"DELETE FROM spawn_condition_values WHERE instance_id = {}", guild_id), false).Success() &&
		database.QueryDatabase(fmt::format(
			"UPDATE character_corpses_backup SET zone_guild_id = {} WHERE zone_guild_id = {}",
			GUILD_NONE, guild_id), false).Success();
}

// Seconds (one hour) a deleted guild's ID stays out of the pool, so an instance zone that is still
// shutting down cannot write corpses or timers into a new guild that reuses the ID.
constexpr int GuildIdReuseDelay = 60 * 60;

constexpr uint32 GuildAbandonmentDay = 24 * 60 * 60;
constexpr std::array<uint32, 9> GuildAbandonmentWarningOffsets = {20, 15, 10, 5, 4, 3, 2, 1, 0};

// A guild's private instances stay open when the configured number of distinct
// forum accounts meet the guild character level, playtime and progression requirements.
// Idle logins do not count.
// Gameplay event types (owner 2026-12-18): AA gain/purchase, level gain, NPC loot, handin, rez,
// combine success, named/raid kills. Gameplay events must span the configured interval.
constexpr const char* GuildActivityEventTypes = "3,4,12,14,22,30,33,45,46";
// Zoning is required only as a continuity heartbeat.
constexpr const char* GuildActivityRequiredLogTypes = "2,3,4,12,14,22,30,33,45,46";
constexpr uint32 GuildActivityRequiredLogTypeCount = 10;
constexpr uint32 GuildActivityZoningEvent = 2;

// The staff shell flag reflects host guild participation during the configured raid kill window.

std::string StaffReason(Database& database, const std::string& reason)
{
	return database.Escape(reason.substr(0, 200));
}

enum class GuildCreationAttemptResult { Recorded, Failed, NameTaken, NameReserved };

GuildCreationAttemptResult RecordGuildCreationAttempt(Database& database, uint32 character_id, uint32 account_id,
                                                      uint32 ip, const std::string& name, bool blocked_name,
                                                      bool& repeated_ip)
{
	constexpr int alert_interval = 5 * 60;
	const auto escaped_name = database.Escape(name);
	// Check existing names and record warnings under the same lock as guild creation.
	GuildChangeTransaction transaction(database);
	if (!transaction) {
		return GuildCreationAttemptResult::Failed;
	}
	auto result = database.QueryDatabase(fmt::format(
		"SELECT "
		"EXISTS (SELECT 1 FROM guilds WHERE LOWER(name) = LOWER('{2}')), "
		"EXISTS (SELECT 1 FROM guild_creation_requests WHERE status = 'pending' "
		" AND LOWER(guild_name) = LOWER('{2}')), "
		"({3} AND NOT EXISTS (SELECT 1 FROM guild_creation_attempts "
		" WHERE account_id = {0} AND guild_name = '{2}' AND warn_blocked_name = 1 "
		" AND attempted_at > UNIX_TIMESTAMP() - {5})), "
		"(EXISTS (SELECT 1 FROM guild_creation_attempts WHERE ip = {1} AND attempted_at > UNIX_TIMESTAMP() - {4}) "
		" OR EXISTS (SELECT 1 FROM guild_creation_requests WHERE ip = {1} AND requested_at > UNIX_TIMESTAMP() - {4}) "
		" OR EXISTS (SELECT 1 FROM guild_self_service WHERE ip = {1} AND action = 'create' "
		"     AND changed_at > UNIX_TIMESTAMP() - {4})), "
		"NOT EXISTS (SELECT 1 FROM guild_creation_attempts WHERE ip = {1} AND warn_repeated_ip = 1 "
		"     AND attempted_at > UNIX_TIMESTAMP() - {5})",
		account_id, ip, escaped_name, static_cast<int>(blocked_name),
		GuildPolicy::SelfServiceCooldownSeconds(), alert_interval), false);
	if (!result.Success() || result.RowCount() != 1) {
		return GuildCreationAttemptResult::Failed;
	}
	auto warnings = *result.begin();
	if (warnings[0][0] == '1') {
		return GuildCreationAttemptResult::NameTaken;
	}
	if (warnings[1][0] == '1') {
		return GuildCreationAttemptResult::NameReserved;
	}
	const bool warn_blocked = warnings[2][0] == '1';
	repeated_ip = warnings[3][0] == '1';
	const bool warn_ip = repeated_ip && warnings[4][0] == '1';
	auto saved = database.QueryDatabase(fmt::format(
		"INSERT INTO guild_creation_attempts (character_id, account_id, ip, guild_name, attempted_at, "
		"blocked_name, warn_blocked_name, warn_repeated_ip, discord_notice_pending) "
		"VALUES ({}, {}, {}, '{}', UNIX_TIMESTAMP(), {}, {}, {}, {})",
		character_id, account_id, ip, escaped_name, static_cast<int>(blocked_name),
		static_cast<int>(warn_blocked), static_cast<int>(warn_ip), static_cast<int>(warn_blocked || warn_ip)), false);
	return saved.Success() && transaction.Commit() ?
		GuildCreationAttemptResult::Recorded : GuildCreationAttemptResult::Failed;
}

std::string GuildCreationEligibilityError(Database& database, int forum_id, const std::string& forum_name)
{
	if (forum_name.empty() && forum_id == 0) {
		return "Link your game account to a forum account before creating a guild.";
	}
	const auto minimum_level = GuildPolicy::CreationMinLevel();
	auto eligible = database.QueryDatabase(fmt::format(
		"SELECT 1 FROM account a JOIN character_data c ON c.account_id = a.id "
		"WHERE {} AND c.level >= {} AND c.is_deleted = 0 LIMIT 1",
		ForumLinkCondition("a", forum_id, forum_name), minimum_level), false);
	if (!eligible.Success()) {
		return "Unable to check your guild creation eligibility. Please try again.";
	}
	return eligible.RowCount() != 0 ? std::string{} :
		fmt::format("Your forum account needs a level {} or higher character on a linked game account.", minimum_level);
}

bool ValidGuildName(const std::string& name)
{
	if (name.size() < NameFilter::MinGuildNameLength || name.size() > NameFilter::MaxGuildNameLength) {
		return false;
	}
	bool letter_required = true;
	for (char ch : name) {
		const bool letter = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
		if (letter_required && !letter) {
			return false;
		}
		if (!letter && ch != ' ' && ch != '-') {
			return false;
		}
		letter_required = !letter;
	}
	return !letter_required;
}

bool HasReservedStaffTitle(const std::string& name)
{
	auto words = " " + Strings::ToLower(name) + " ";
	std::replace(words.begin(), words.end(), '-', ' ');
	static constexpr const char* titles[] = {
		" game master ", " game masters ", " gamemaster ", " gamemasters ", " gm ", " g m ",
		" csr ", " c s r ", " senior guide ", " server admin ", " server administrator ",
		" server staff ", " quarm staff ",
	};
	return std::any_of(std::begin(titles), std::end(titles), [&words](const char* title) {
		return words.find(title) != std::string::npos;
	});
}

std::string GuildNameError(Database& database, const std::string& name, bool* blocked_name = nullptr)
{
	const bool valid_format = ValidGuildName(name);
	// Report a blocked submission even if a separate formatting rule would reject it.
	if (valid_format || (blocked_name && name.size() <= NameFilter::MaxGuildNameLength)) {
		if (HasReservedStaffTitle(name)) {
			if (blocked_name) {
				*blocked_name = true;
			}
			return "That guild name contains a staff title reserved for server staff.";
		}
		const auto allowed = NameFilter::CheckBlockedNames(database, name, true);
		if (allowed && !*allowed) {
			if (blocked_name) {
				*blocked_name = true;
			}
			return "That guild name is blocked. Inappropriate guild names may result in GM action.";
		}
		if (valid_format) {
			return allowed ? std::string{} : "The name filter is unavailable. Please try again.";
		}
	}
	return fmt::format(
		"Use {} to {} characters. Use letters with single spaces or hyphens between words.",
		NameFilter::MinGuildNameLength, NameFilter::MaxGuildNameLength);
}
}

const char *const BaseGuildManager::GuildActionNames[_MaxGuildAction] =
{ "HearGuildChat", "SpeakGuildChat", "Invite", "Remove", "Promote", "Demote", "Set_MOTD", "War/Peace" };

BaseGuildManager::BaseGuildManager()
: m_db(nullptr)
{
}

BaseGuildManager::~BaseGuildManager() {
	ClearGuilds();
}



bool BaseGuildManager::LoadGuilds() {

	ClearGuilds();

	if(m_db == nullptr) {
		Log(Logs::Detail, Logs::Guilds, "Requested to load guilds when we have no database object.");
		return(false);
	}

	std::string query("SELECT id, name, leader, minstatus, motd, motd_setter,channel,url, raid_enabled FROM guilds");
	std::map<uint32, GuildInfo *>::iterator res;

	auto results = m_db->QueryDatabase(query);

	if (!results.Success())
	{
		return false;
	}

	for (auto row=results.begin();row!=results.end();++row)
		_CreateGuild(atoi(row[0]), row[1], atoi(row[2]), atoi(row[3]), row[4], row[5], row[6], row[7], atoi(row[8]));

    query = "SELECT guild_id,`rank`,title,can_hear,can_speak,can_invite,can_remove,can_promote,can_demote,can_motd,can_warpeace FROM guild_ranks";
	results = m_db->QueryDatabase(query);

	if (!results.Success())
	{
		return false;
	}

	for (auto row=results.begin();row!=results.end();++row)
	{
		uint32 guild_id = atoi(row[0]);
		uint8 rankn = atoi(row[1]);

		if(rankn > GUILD_MAX_RANK) {
			Log(Logs::Detail, Logs::Guilds, "Found invalid (too high) rank %d for guild %d, skipping.", rankn, guild_id);
			continue;
		}

		res = m_guilds.find(guild_id);
		if(res == m_guilds.end()) {
			Log(Logs::Detail, Logs::Guilds, "Found rank %d for non-existent guild %d, skipping.", rankn, guild_id);
			continue;
		}

		RankInfo &rank = res->second->ranks[rankn];

		rank.name = row[2];
		rank.permissions[GUILD_HEAR] = (row[3][0] == '1')?true:false;
		rank.permissions[GUILD_SPEAK] = (row[4][0] == '1')?true:false;
		rank.permissions[GUILD_INVITE] = (row[5][0] == '1')?true:false;
		rank.permissions[GUILD_REMOVE] = (row[6][0] == '1')?true:false;
		rank.permissions[GUILD_PROMOTE] = (row[7][0] == '1')?true:false;
		rank.permissions[GUILD_DEMOTE] = (row[8][0] == '1')?true:false;
		rank.permissions[GUILD_MOTD] = (row[9][0] == '1')?true:false;
		rank.permissions[GUILD_WARPEACE] = (row[10][0] == '1')?true:false;
	}

	return true;
}

bool BaseGuildManager::RefreshGuild(uint32 guild_id) {
	if(m_db == nullptr) {
		Log(Logs::Detail, Logs::Guilds, "Requested to refresh guild %d when we have no database object.", guild_id);
		return(false);
	}

	std::string query = StringFormat("SELECT name, leader, minstatus, motd, motd_setter, channel, url, raid_enabled FROM guilds WHERE id=%lu", (unsigned long)guild_id);
	std::map<uint32, GuildInfo *>::iterator res;
	GuildInfo *info;

	// load up all the guilds
	auto results = m_db->QueryDatabase(query);

	if (!results.Success())
	{
		return false;
	}

	if (results.RowCount() == 0)
	{
		Log(Logs::Detail, Logs::Guilds, "Unable to find guild %d in the database.", guild_id);
		return false;
	}

	auto row = results.begin();

	info = _CreateGuild(guild_id, row[0], atoi(row[1]), atoi(row[2]), row[3], row[4], row[5], row[6], atoi(row[7]));

    query = StringFormat("SELECT guild_id, `rank`, title, can_hear, can_speak, can_invite, can_remove, can_promote, can_demote, can_motd, can_warpeace "
                        "FROM guild_ranks WHERE guild_id=%lu", (unsigned long)guild_id);
	results = m_db->QueryDatabase(query);

	if (!results.Success())
	{
		return false;
	}

	for (auto row=results.begin();row!=results.end();++row)
	{
		uint8 rankn = atoi(row[1]);

		if(rankn > GUILD_MAX_RANK) {
			Log(Logs::Detail, Logs::Guilds, "Found invalid (too high) rank %d for guild %d, skipping.", rankn, guild_id);
			continue;
		}

		RankInfo &rank = info->ranks[rankn];

		rank.name = row[2];
		rank.permissions[GUILD_HEAR] = (row[3][0] == '1') ? true: false;
		rank.permissions[GUILD_SPEAK] = (row[4][0] == '1') ? true: false;
		rank.permissions[GUILD_INVITE] = (row[5][0] == '1') ? true: false;
		rank.permissions[GUILD_REMOVE] = (row[6][0] == '1') ? true: false;
		rank.permissions[GUILD_PROMOTE] = (row[7][0] == '1') ? true: false;
		rank.permissions[GUILD_DEMOTE] = (row[8][0] == '1') ? true: false;
		rank.permissions[GUILD_MOTD] = (row[9][0] == '1') ? true: false;
		rank.permissions[GUILD_WARPEACE] = (row[10][0] == '1') ? true: false;
	}

	Log(Logs::Detail, Logs::Guilds, "Successfully refreshed guild %d from the database.", guild_id);

	return true;
}

BaseGuildManager::GuildInfo *BaseGuildManager::_CreateGuild(uint32 guild_id, const char *guild_name, uint32 leader_char_id, uint8 minstatus, const char *guild_motd, const char *motd_setter, const char *Channel, const char *URL, uint8 raid_enabled)
{
	std::map<uint32, GuildInfo *>::iterator res;

	//remove any old entry.
	res = m_guilds.find(guild_id);
	if(res != m_guilds.end()) {
		delete res->second;
		m_guilds.erase(res);
	}

	//make the new entry and store it into the map.
	auto info = new GuildInfo;
	info->name = guild_name;
	info->leader_char_id = leader_char_id;
	info->minstatus = minstatus;
	info->motd = guild_motd;
	info->motd_setter = motd_setter;
	info->url = URL;
	info->channel = Channel;
	info->raid_enabled = raid_enabled;
	m_guilds[guild_id] = info;

	//now setup default ranks (everything defaults to false)
	info->ranks[0].name = "Member";
	info->ranks[0].permissions[GUILD_HEAR] = true;
	info->ranks[0].permissions[GUILD_SPEAK] = true;
	info->ranks[1].name = "Officer";
	info->ranks[1].permissions[GUILD_HEAR] = true;
	info->ranks[1].permissions[GUILD_SPEAK] = true;
	info->ranks[1].permissions[GUILD_INVITE] = true;
	info->ranks[1].permissions[GUILD_REMOVE] = true;
	info->ranks[1].permissions[GUILD_MOTD] = true;
	info->ranks[2].name = "Leader";
	info->ranks[2].permissions[GUILD_HEAR] = true;
	info->ranks[2].permissions[GUILD_SPEAK] = true;
	info->ranks[2].permissions[GUILD_INVITE] = true;
	info->ranks[2].permissions[GUILD_REMOVE] = true;
	info->ranks[2].permissions[GUILD_PROMOTE] = true;
	info->ranks[2].permissions[GUILD_DEMOTE] = true;
	info->ranks[2].permissions[GUILD_MOTD] = true;
	info->ranks[2].permissions[GUILD_WARPEACE] = true;

	return(info);
}

bool BaseGuildManager::_StoreGuildDB(uint32 guild_id) {
	if(m_db == nullptr) {
		Log(Logs::Detail, Logs::Guilds, "Requested to store guild %d when we have no database object.", guild_id);
		return(false);
	}

	std::map<uint32, GuildInfo *>::const_iterator res;
	res = m_guilds.find(guild_id);
	if(res == m_guilds.end()) {
		Log(Logs::Detail, Logs::Guilds, "Requested to store non-existent guild %d", guild_id);
		return(false);
	}
	GuildInfo *info = res->second;

	//escape our strings.
	auto name_esc = new char[info->name.length() * 2 + 1];
	auto motd_esc = new char[info->motd.length() * 2 + 1];
	auto motd_set_esc = new char[info->motd_setter.length() * 2 + 1];
	m_db->DoEscapeString(name_esc, info->name.c_str(), info->name.length());
	m_db->DoEscapeString(motd_esc, info->motd.c_str(), info->motd.length());
	m_db->DoEscapeString(motd_set_esc, info->motd_setter.c_str(), info->motd_setter.length());

	//insert the new `guilds` entry
	std::string query = StringFormat("INSERT INTO guilds (id,name,leader,minstatus,motd,motd_setter) VALUES(%lu,'%s',%lu,%d,'%s', '%s')",
		(unsigned long)guild_id, name_esc, (unsigned long)info->leader_char_id, info->minstatus, motd_esc, motd_set_esc);
	auto results = m_db->QueryDatabase(query, false);

	if (!results.Success())
	{
		safe_delete_array(name_esc);
		safe_delete_array(motd_esc);
		safe_delete_array(motd_set_esc);
		return false;
	}
	safe_delete_array(name_esc);
	safe_delete_array(motd_esc);
	safe_delete_array(motd_set_esc);

	//now insert the new ranks
	uint8 rank;
	for(rank = 0; rank <= GUILD_MAX_RANK; rank++) {
		const RankInfo &rankInfo = info->ranks[rank];

		auto title_esc = new char[rankInfo.name.length() * 2 + 1];
		m_db->DoEscapeString(title_esc, rankInfo.name.c_str(), rankInfo.name.length());

        query = StringFormat("INSERT INTO guild_ranks "
        "(guild_id,`rank`,title,can_hear,can_speak,can_invite,can_remove,can_promote,can_demote,can_motd,can_warpeace)"
		" VALUES(%d,%d,'%s',%d,%d,%d,%d,%d,%d,%d,%d)",
			guild_id, rank, title_esc,
			rankInfo.permissions[GUILD_HEAR],
			rankInfo.permissions[GUILD_SPEAK],
			rankInfo.permissions[GUILD_INVITE],
			rankInfo.permissions[GUILD_REMOVE],
			rankInfo.permissions[GUILD_PROMOTE],
			rankInfo.permissions[GUILD_DEMOTE],
			rankInfo.permissions[GUILD_MOTD],
			rankInfo.permissions[GUILD_WARPEACE]);
		results = m_db->QueryDatabase(query, false);

		if (!results.Success())
		{
			safe_delete_array(title_esc);
			return false;
		}
		safe_delete_array(title_esc);
	}

	Log(Logs::Detail, Logs::Guilds, "Stored guild %d in the database", guild_id);

	return true;
}

std::optional<uint32> BaseGuildManager::_GetFreeGuildID(uint32 preferred_id, uint32 ignored_request_id, uint32* available_slots)
{
	const auto cap = RuleI(Guild, MaxGuilds);
	auto occupied = m_db->QueryDatabase(fmt::format(
		"SELECT id FROM guilds UNION SELECT guild_id FROM guild_ranks "
		"UNION SELECT guild_id FROM guild_self_service WHERE action = 'disband' AND changed_at > UNIX_TIMESTAMP() - {2} "
		"UNION SELECT guild_id FROM guild_staff_actions WHERE action IN ('disband', 'abandoned') "
		"AND acted_at > UNIX_TIMESTAMP() - {2} "
		"UNION SELECT pending_guild_id FROM guild_creation_requests "
		"WHERE pending_guild_id IS NOT NULL AND id <> {1} "
		"UNION SELECT e_zone_guild_id FROM character_data WHERE e_zone_guild_id >= 2 AND e_zone_guild_id < {0} "
		"UNION SELECT zone_guild_id FROM character_corpses WHERE zone_guild_id >= 2 AND zone_guild_id < {0} "
		"UNION SELECT guild_id FROM respawn_times WHERE guild_id >= 2 AND guild_id < {0} "
		"UNION SELECT CAST(value AS UNSIGNED) FROM quest_globals WHERE name LIKE 'time!_guild!_%' ESCAPE '!' "
		// Accounts force-assigned to an ID would auto-join whichever guild receives it.
		"UNION SELECT force_guild_id FROM account WHERE force_guild_id >= 2 AND force_guild_id < {0} "
		"UNION SELECT spawn_condition_values.instance_id FROM spawn_condition_values "
		"WHERE spawn_condition_values.instance_id >= 2 AND spawn_condition_values.instance_id < {0} "
		"UNION SELECT zone_guild_id FROM character_corpses_backup WHERE zone_guild_id >= 2 AND zone_guild_id < {0} "
		"UNION SELECT guild_id FROM guild_activity_status WHERE guild_id >= 2 AND guild_id < {0} "
		"UNION SELECT guild_id FROM guild_instance_boss_kills WHERE guild_id >= 2 AND guild_id < {0}",
		cap, ignored_request_id, GuildIdReuseDelay), false);
	if (!occupied.Success()) {
		return std::nullopt;
	}

	const auto upper_bound = static_cast<uint32>(std::max(cap, 2));
	std::set<uint32> unavailable;
	for (auto row : occupied) {
		const auto id = Strings::ToUnsignedInt(row[0]);
		if (id >= 2 && id < upper_bound) {
			unavailable.insert(id);
		}
	}
	if (available_slots) {
		*available_slots = upper_bound - 2 - static_cast<uint32>(unavailable.size());
	}
	if (preferred_id != GUILD_NONE) {
		return preferred_id >= 2 && preferred_id < upper_bound &&
		       unavailable.count(preferred_id) == 0 ? preferred_id : GUILD_NONE;
	}
	for (int id = 2; id < cap; ++id) {
		if (unavailable.count(id) == 0) {
			return id;
		}
	}
	return GUILD_NONE;
}

bool BaseGuildManager::CheckGuildCapacity()
{
	if (!m_db) {
		return false;
	}
	GuildChangeTransaction transaction(*m_db);
	if (!transaction) {
		return false;
	}
	uint32 available_slots = 0;
	return _GetFreeGuildID(GUILD_NONE, 0, &available_slots).has_value() &&
		QueueGuildSlotWarning(*m_db, available_slots) && transaction.Commit();
}

bool BaseGuildManager::ExpirePendingGuildRequests()
{
	if (!m_db) {
		return false;
	}
	const auto due = fmt::format("status = 'pending' AND requested_at <= UNIX_TIMESTAMP() - {}",
		GuildPolicy::RequestReviewWindowSeconds());
	auto outstanding = m_db->QueryDatabase(fmt::format(
		"SELECT EXISTS(SELECT 1 FROM guild_creation_requests WHERE {0}) "
		"OR EXISTS(SELECT 1 FROM guild_disband_requests WHERE {0})", due), false);
	if (!outstanding.Success() || outstanding.RowCount() != 1) {
		return false;
	}
	if ((*outstanding.begin())[0][0] == '0') {
		return true;
	}

	GuildChangeTransaction transaction(*m_db);
	if (!transaction) {
		return false;
	}
	auto creations = m_db->QueryDatabase(fmt::format(
		"SELECT id, pending_guild_id FROM guild_creation_requests WHERE {} ORDER BY id FOR UPDATE", due), false);
	if (!creations.Success()) {
		return false;
	}
	for (auto row : creations) {
		auto expired = m_db->QueryDatabase(fmt::format(
			"UPDATE guild_creation_requests r "
			"CROSS JOIN (SELECT COUNT(*) AS total FROM guild_creation_requests WHERE status = 'pending') pending "
			"SET r.status = 'expired', r.reviewed_at = UNIX_TIMESTAMP(), r.review_notice_pending = 1, "
			"r.discord_notice_pending = 0, r.discord_review_notice_pending = 1, "
			"r.discord_pending_count = pending.total - 1, r.discord_notice_queued_at = CURRENT_TIMESTAMP(6) "
			"WHERE r.id = {} AND r.status = 'pending'", row[0]), false);
		if (!expired.Success() || expired.RowsAffected() != 1) {
			return false;
		}
		if (row[1]) {
			const auto guild_id = Strings::ToUnsignedInt(row[1]);
			uint32 available_slots = 0;
			const auto released_id = _GetFreeGuildID(guild_id, 0, &available_slots);
			if (!released_id || (*released_id == guild_id && !QueueGuildSlotWarning(*m_db, available_slots))) {
				return false;
			}
		}
	}

	auto disbands = m_db->QueryDatabase(fmt::format(
		"UPDATE guild_disband_requests SET status = 'expired', reviewed_at = UNIX_TIMESTAMP(), "
		"review_notice_pending = 1, discord_notice_pending = 0 WHERE {}", due), false);
	return disbands.Success() && transaction.Commit();
}

bool BaseGuildManager::ReservePendingGuildCreationIds()
{
	if (!ExpirePendingGuildRequests()) {
		return false;
	}
	auto outstanding = m_db->QueryDatabase(std::string(
		"SELECT 1 FROM guild_creation_requests WHERE status = 'pending' AND guild_id IS NULL LIMIT 1"), false);
	if (!outstanding.Success() || outstanding.RowCount() == 0) {
		return outstanding.Success();
	}

	GuildChangeTransaction transaction(*m_db);
	if (!transaction) {
		return false;
	}
	auto requests = m_db->QueryDatabase(std::string(
		"SELECT id FROM guild_creation_requests WHERE status = 'pending' AND guild_id IS NULL "
		"ORDER BY id FOR UPDATE"), false);
	if (!requests.Success()) {
		return false;
	}
	for (auto row : requests) {
		uint32 available_slots = 0;
		const auto guild_id = _GetFreeGuildID(GUILD_NONE, 0, &available_slots);
		if (!guild_id) {
			return false;
		}
		if (*guild_id == GUILD_NONE) {
			break;
		}
		auto reserved = m_db->QueryDatabase(fmt::format(
			"UPDATE guild_creation_requests SET guild_id = {} "
			"WHERE id = {} AND status = 'pending' AND guild_id IS NULL", *guild_id, row[0]), false);
		if (!reserved.Success() || reserved.RowsAffected() != 1 ||
		    !QueueGuildSlotWarning(*m_db, available_slots - 1)) {
			return false;
		}
	}
	return transaction.Commit();
}

uint32 BaseGuildManager::CreateGuild(const char* name, uint32 leader_char_id)
{
	if (!m_db || !name || !GuildNameError(*m_db, name).empty()) {
		return GUILD_NONE;
	}
	GuildChangeTransaction transaction(*m_db);
	if (!transaction) {
		return GUILD_NONE;
	}
	uint32 available_slots = 0;
	const auto available_id = _GetFreeGuildID(GUILD_NONE, 0, &available_slots);
	if (!available_id || *available_id == GUILD_NONE) {
		return GUILD_NONE;
	}
	const auto guild_id = DBCreateGuild(name, leader_char_id, *available_id);
	if (guild_id == GUILD_NONE) {
		return GUILD_NONE;
	}
	if (!QueueGuildSlotWarning(*m_db, available_slots - 1) || !transaction.Commit()) {
		LocalDeleteGuild(guild_id);
		return GUILD_NONE;
	}
	SendGuildRefresh(guild_id, true, false, false, false);
	SendCharRefresh(GUILD_NONE, guild_id, leader_char_id);
	return guild_id;
}

std::string BaseGuildManager::GuildCreationEligibility(uint32 account_id) const
{
	if (!m_db) {
		return "Unable to check your guild creation eligibility. Please try again.";
	}
	auto result = m_db->QueryDatabase(fmt::format(
		"SELECT forum_id, LOWER(TRIM(forum_name)) FROM account WHERE id = {}", account_id), false);
	if (!result.Success() || result.RowCount() != 1) {
		return "Unable to check your guild creation eligibility. Please try again.";
	}
	auto row = *result.begin();
	return GuildCreationEligibilityError(*m_db, std::max(0, std::atoi(row[0])),
		m_db->Escape(row[1] ? row[1] : ""));
}

bool BaseGuildManager::ChangePlayerGuild(uint32 character_id, uint32 account_id, uint32 ip,
                                      const std::string& name, uint32 disband_id, std::string& message,
                                      uint32 request_id, uint32 reviewer_character_id, uint32 reviewer_account_id)
{
	const bool disband = disband_id != 0;
	message = disband ? "The guild change could not be saved. Please try again." :
		"Guild creation is temporarily unavailable. Please try again.";
	if (!m_db || disband_id == 1 || disband_id == GUILD_NONE || !ExpirePendingGuildRequests()) {
		return false;
	}
	if (ip == 0) {
		message = "Your connection could not be verified. Log in again and retry the guild request.";
		return false;
	}
	bool repeated_ip = false;
	if (!disband) {
		bool blocked_name = false;
		auto error = GuildNameError(*m_db, name, &blocked_name);
		if (request_id == 0 && (error.empty() || blocked_name)) {
			const auto attempt = RecordGuildCreationAttempt(*m_db, character_id, account_id, ip, name, blocked_name, repeated_ip);
			if (attempt == GuildCreationAttemptResult::NameTaken) {
				message = "That guild name is already in use.";
				return false;
			}
			if (attempt == GuildCreationAttemptResult::NameReserved) {
				message = "That guild name already has a request pending GM review.";
				return false;
			}
			if (attempt == GuildCreationAttemptResult::Failed) {
				LogError("Could not record a guild creation attempt for character ID {}.", character_id);
			}
		}
		if (!error.empty()) {
			message = std::move(error);
			return false;
		}
	}

	GuildChangeTransaction transaction(*m_db);
	if (!transaction) {
		return false;
	}

	const auto query = [this](const std::string& sql) { return m_db->QueryDatabase(sql, false); };
	auto owner = query(fmt::format(
		"SELECT a.forum_id, LOWER(TRIM(a.forum_name)), a.force_guild_id "
		"FROM account a JOIN character_data c ON c.account_id = a.id "
		"WHERE a.id = {} AND c.id = {} AND c.is_deleted = 0 FOR UPDATE",
		account_id, character_id));
	if (!owner.Success()) {
		message = "Could not verify ownership of this character. Please try again.";
		return false;
	}
	if (owner.RowCount() != 1) {
		message = "This character could not be verified on your account. Log in again and retry.";
		return false;
	}
	auto owner_row = *owner.begin();
	if (!owner_row[2] || Strings::ToUnsignedInt(owner_row[2]) != 0) {
		message = "This account has a server-assigned guild and cannot submit guild requests.";
		return false;
	}
	const auto forum_id = std::max(0, std::atoi(owner_row[0]));
	const std::string normalized_forum_name = owner_row[1] ? owner_row[1] : "";
	const auto forum_name = m_db->Escape(normalized_forum_name);
	const auto linked_account = ForumLinkCondition("a", forum_id, forum_name);
	if (!disband) {
		if (const auto error = GuildCreationEligibilityError(*m_db, forum_id, forum_name); !error.empty()) {
			message = error;
			return false;
		}
		// A guild whose leader character is missing or deleted still counts against the
		// forum account of its last known leader until a GM resolves it.
		auto existing_leadership = query(fmt::format(
			"SELECT c.name, g.name, c.id IS NULL OR c.is_deleted <> 0 OR gm.char_id IS NULL FROM guilds g "
			"LEFT JOIN character_data c ON c.id = g.leader "
			"LEFT JOIN guild_members gm ON gm.char_id = g.leader AND gm.guild_id = g.id "
			"JOIN account a ON a.id = COALESCE(c.account_id, NULLIF(g.leader_account_id, 0)) "
			"WHERE g.id > 1 AND {} ORDER BY g.id LIMIT 1", linked_account));
		if (!existing_leadership.Success()) {
			return false;
		}
		if (existing_leadership.RowCount() != 0) {
			auto leader = *existing_leadership.begin();
			message = leader[2][0] == '1' ?
				fmt::format("'{}' on your linked forum account has no active leader. Petition a GM to transfer "
					"leadership or disband it before creating another guild.", leader[1]) :
				fmt::format("{} already leads '{}' on your linked forum account.", leader[0], leader[1]);
			return false;
		}
		if (request_id == 0) {
			auto rejected = query(fmt::format(
				"SELECT r.reviewed_at + {0} - UNIX_TIMESTAMP() "
				"FROM guild_creation_requests r LEFT JOIN account a ON a.id = r.account_id "
				"WHERE r.status = 'rejected' AND r.reviewed_at > UNIX_TIMESTAMP() - {0} "
				"AND (r.account_id = {1} OR r.ip = {2} OR {3}) "
				"ORDER BY r.reviewed_at DESC LIMIT 1",
				GuildPolicy::CreationRejectionCooldownSeconds(), account_id, ip, linked_account));
			if (!rejected.Success()) {
				message = "Could not check the guild request cooldown. Please try again.";
				return false;
			}
			if (rejected.RowCount() != 0) {
				message = fmt::format("A recent guild creation request was rejected. Try again in {}.",
					Strings::SecondsToTime(std::atoi((*rejected.begin())[0])));
				return false;
			}
		}
	}
	auto cooldown = query(fmt::format(
		"SELECT h.changed_at + {0} - UNIX_TIMESTAMP(), h.account_id = {1}, COALESCE({3} OR {4}, 0) "
		"FROM guild_self_service h LEFT JOIN account a ON a.id = h.account_id "
		"WHERE h.changed_at > UNIX_TIMESTAMP() - {0} AND "
		"(h.account_id = {1} OR h.ip = {2} OR {3} OR {4}) "
		"ORDER BY h.changed_at DESC LIMIT 1",
		GuildPolicy::SelfServiceCooldownSeconds(), account_id, ip,
		ForumLinkCondition("h", forum_id, forum_name), linked_account));
	if (!cooldown.Success()) {
		message = "Could not check the guild request cooldown. Please try again.";
		return false;
	}
	if (cooldown.RowCount() != 0) {
		auto row = *cooldown.begin();
		const char* scope = "IP address";
		if (Strings::ToUnsignedInt(row[1])) {
			scope = "game account";
		} else if (Strings::ToUnsignedInt(row[2])) {
			scope = "forum account";
		}
		message = fmt::format("Your {} is on the {}-day guild request cooldown. Try again in {}.",
			scope, GuildPolicy::SelfServiceCooldownDays(), Strings::SecondsToTime(std::atoi(row[0])));
		return false;
	}

	auto membership = query(fmt::format("SELECT guild_id FROM guild_members WHERE char_id = {} FOR UPDATE", character_id));
	if (!membership.Success()) {
		return false;
	}

	auto guild_id = disband_id;
	if (disband) {
		auto guild = query(fmt::format("SELECT id FROM guilds WHERE id = {} AND leader = {} FOR UPDATE",
			guild_id, character_id));
		if (!guild.Success() || guild.RowCount() != 1 || membership.RowCount() != 1 ||
		    Strings::ToUnsignedInt((*membership.begin())[0]) != guild_id) {
			message = "Only the current leader can disband this guild.";
			return false;
		}

		if (!CheckGuildDisbandAssignment(*m_db, guild_id, message)) {
			return false;
		}

		if (request_id == 0) {
			auto pending = query(fmt::format(
				"SELECT id FROM guild_disband_requests WHERE guild_id = {} AND status = 'pending' LIMIT 1",
				guild_id));
			if (!pending.Success()) {
				return false;
			}
			if (pending.RowCount() != 0) {
				message = fmt::format("This guild already has a pending disband request #{}.", (*pending.begin())[0]);
				return false;
			}
			auto queued = query(fmt::format(
				"INSERT INTO guild_disband_requests (guild_id, character_id, account_id, ip, requested_at, discord_notice_pending) "
				"VALUES ({}, {}, {}, {}, UNIX_TIMESTAMP(), 1)", guild_id, character_id, account_id, ip));
			if (!queued.Success() || !transaction.Commit()) {
				return false;
			}
			message = fmt::format("Guild disband request #{} queued for GM review.", queued.LastInsertedID());
			return true;
		}

		auto pending = query(fmt::format(
			"SELECT id FROM guild_disband_requests WHERE id = {} AND guild_id = {} AND character_id = {} "
			"AND account_id = {} AND ip = {} AND status = 'pending' "
			"AND requested_at > UNIX_TIMESTAMP() - {} FOR UPDATE",
			request_id, guild_id, character_id, account_id, ip, GuildPolicy::RequestReviewWindowSeconds()));
		if (!pending.Success() || pending.RowCount() != 1) {
			message = "That guild disband request is no longer pending.";
			return false;
		}

		// The requester and anyone on the requester's forum identity must get independent review.
		auto reviewer = query(fmt::format(
			"SELECT a.forum_id, LOWER(TRIM(a.forum_name)), COALESCE({}, 0) "
			"FROM account a JOIN character_data c ON c.account_id = a.id "
			"WHERE a.id = {} AND c.id = {} AND a.status >= {} AND c.is_deleted = 0",
			linked_account, reviewer_account_id, reviewer_character_id, static_cast<int>(AccountStatus::GMAdmin)));
		if (!reviewer.Success() || reviewer.RowCount() != 1 || reviewer_account_id == account_id ||
		    (*reviewer.begin())[2][0] == '1') {
			message = "An independent GM administrator must approve this request.";
			return false;
		}
		auto reviewer_row = *reviewer.begin();
		const auto reviewer_forum = std::max(0, std::atoi(reviewer_row[0]));
		const auto reviewer_name = m_db->Escape(reviewer_row[1] ? reviewer_row[1] : "");
		auto affiliated = query(fmt::format(
			"SELECT 1 FROM guild_members gm JOIN character_data c ON c.id = gm.char_id "
			"JOIN account a ON a.id = c.account_id WHERE gm.guild_id = {} "
			"AND (a.id = {} OR {}) LIMIT 1",
			guild_id, reviewer_account_id, ForumLinkCondition("a", reviewer_forum, reviewer_name)));
		if (!affiliated.Success() || affiliated.RowCount() != 0) {
			message = "A GM administrator with no characters in the guild must approve this request.";
			return false;
		}
	} else {
		if (membership.RowCount() != 0) {
			message = "Leave your current guild before creating a guild.";
			return false;
		}
		const auto escaped_name = m_db->Escape(name);
		auto duplicate = query(fmt::format("SELECT id FROM guilds WHERE LOWER(name) = LOWER('{}') LIMIT 1",
			escaped_name));
		if (!duplicate.Success()) {
			return false;
		}
		if (duplicate.RowCount() != 0) {
			message = "That guild name is already in use.";
			return false;
		}
		if (request_id == 0) {
			auto pending = query(fmt::format(
				"SELECT r.id, r.guild_id, r.account_id = {0} OR COALESCE({2}, 0), r.ip = {1} "
				"FROM guild_creation_requests r LEFT JOIN account a ON a.id = r.account_id "
				"WHERE r.status = 'pending' AND (r.account_id = {0} OR {2} OR r.ip = {1} "
				"OR LOWER(r.guild_name) = LOWER('{3}')) "
				"ORDER BY 3 DESC, 4 DESC, r.id LIMIT 1", account_id, ip, linked_account, escaped_name));
			if (!pending.Success()) {
				return false;
			}
			if (pending.RowCount() != 0) {
				auto existing = *pending.begin();
				if (existing[2][0] == '1') {
					message = fmt::format("Your account or a linked forum account already has pending guild request #{}.", existing[0]);
				} else if (existing[3][0] == '1') {
					message = "A guild creation request from your IP address is already pending GM review.";
				} else {
					message = "That guild name already has a request pending GM review.";
				}
				return false;
			}
			uint32 available_slots = 0;
			const auto available_id = _GetFreeGuildID(GUILD_NONE, 0, &available_slots);
			if (!available_id) {
				message = "Could not check for an available guild slot. Please try again.";
				return false;
			}
			if (*available_id == GUILD_NONE) {
				message = "All guild slots are in use. Please try again when one opens.";
				return false;
			}
			guild_id = *available_id;
			auto sequence_name = normalized_forum_name;
			if (sequence_name.empty()) {
				auto named_accounts = query(fmt::format(
					"SELECT DISTINCT LOWER(TRIM(forum_name)) FROM account "
					"WHERE forum_id = {} AND TRIM(forum_name) <> '' LIMIT 2", forum_id));
				if (!named_accounts.Success()) {
					return false;
				}
				if (named_accounts.RowCount() == 1) {
					sequence_name = (*named_accounts.begin())[0];
				}
			}
			const auto forum_key = m_db->Escape(sequence_name.empty()
				? fmt::format("id:{}", forum_id)
				: "name:" + sequence_name);
			// GuildChangeTransaction holds the lifecycle lock until commit.
			auto sequence = query(fmt::format(
				"SELECT COALESCE(MAX(forum_request_number), 0) + 1 "
				"FROM guild_creation_requests WHERE forum_request_key = '{}'", forum_key));
			if (!sequence.Success() || sequence.RowCount() != 1) {
				return false;
			}
			const auto forum_request_number = Strings::ToUnsignedBigInt((*sequence.begin())[0]);
			auto queued = query(fmt::format(
				"INSERT INTO guild_creation_requests "
				"(guild_name, guild_id, character_id, account_id, ip, requested_at, discord_pending_count, discord_notice_queued_at, repeated_ip, "
				"forum_request_key, forum_request_number) "
				"SELECT '{}', {}, {}, {}, {}, UNIX_TIMESTAMP(), COUNT(*) + 1, CURRENT_TIMESTAMP(6), {}, '{}', {} "
				"FROM guild_creation_requests WHERE status = 'pending'",
				escaped_name, guild_id, character_id, account_id, ip, static_cast<int>(repeated_ip),
				forum_key, forum_request_number));
			if (!queued.Success() || !QueueGuildSlotWarning(*m_db, available_slots - 1) || !transaction.Commit()) {
				message = "Could not save your request for GM review. Please try again.";
				return false;
			}
			message = fmt::format("Forum request #{}. Review ID: {}. Reserved Guild ID: {}. Your guild '{}' is pending GM approval.",
				forum_request_number, queued.LastInsertedID(), guild_id, name);
			return true;
		}

		auto pending = query(fmt::format(
			"SELECT r.pending_guild_id, a.id = r.account_id OR COALESCE({}, 0) FROM guild_creation_requests r "
			"JOIN character_data c ON c.id = {} AND c.account_id = {} AND c.is_deleted = 0 "
			"JOIN account a ON a.id = c.account_id AND a.status >= {} "
			"WHERE r.id = {} AND r.character_id = {} AND r.account_id = {} AND r.ip = {} "
			"AND r.guild_name = '{}' AND r.pending_guild_id IS NOT NULL "
			"AND r.requested_at > UNIX_TIMESTAMP() - {} FOR UPDATE",
			linked_account, reviewer_character_id, reviewer_account_id, static_cast<int>(AccountStatus::GMAdmin),
			request_id, character_id, account_id, ip, escaped_name, GuildPolicy::RequestReviewWindowSeconds()));
		if (!pending.Success() || pending.RowCount() != 1) {
			message = "A GM administrator must approve a pending guild creation request.";
			return false;
		}
		if ((*pending.begin())[1][0] == '1') {
			message = "An independent GM administrator must approve this guild request.";
			return false;
		}
		const auto reserved_id = Strings::ToUnsignedInt((*pending.begin())[0]);
		const auto available_id = _GetFreeGuildID(reserved_id, request_id);
		if (!available_id) {
			message = "Could not verify the reserved guild slot. Please try again.";
			return false;
		}
		if (*available_id != reserved_id) {
			message = "The requested guild ID is no longer available.";
			return false;
		}
		guild_id = DBCreateGuild(name.c_str(), character_id, reserved_id);
		if (guild_id == GUILD_NONE) {
			message = "The guild could not be created in its reserved slot.";
			return false;
		}
	}

	const auto record = fmt::format(
		"INSERT INTO guild_self_service (guild_id, character_id, account_id, forum_id, forum_name, ip, action, changed_at) "
		"VALUES ({}, {}, {}, {}, '{}', {}, '{}', UNIX_TIMESTAMP())",
		guild_id, character_id, account_id, forum_id, forum_name, ip, disband ? "disband" : "create");

	const bool saved = disband ? DBDeleteGuild(guild_id) &&
		query(fmt::format(
			"UPDATE guild_disband_requests SET status = 'approved', reviewed_at = UNIX_TIMESTAMP(), "
			"reviewer_character_id = {}, discord_notice_pending = 0 WHERE id = {} AND status = 'pending' "
			"AND requested_at > UNIX_TIMESTAMP() - {}",
			reviewer_character_id, request_id, GuildPolicy::RequestReviewWindowSeconds())).RowsAffected() == 1 :
		query(fmt::format("INSERT INTO guild_members (char_id, guild_id, rank, public_note) VALUES ({}, {}, {}, '')",
			character_id, guild_id, GUILD_LEADER)).Success() &&
		query(fmt::format("UPDATE guilds SET raid_enabled = 1 WHERE id = {}", guild_id)).Success() &&
		query(fmt::format(
			"UPDATE guild_creation_requests r "
			"CROSS JOIN (SELECT COUNT(*) AS total FROM guild_creation_requests WHERE status = 'pending') pending "
			"SET r.status = 'approved', r.guild_id = {}, r.reviewed_at = UNIX_TIMESTAMP(), "
			"r.reviewer_character_id = {}, r.review_notice_pending = 1, r.discord_notice_pending = 0, "
			"r.discord_review_notice_pending = 1, r.discord_pending_count = pending.total - 1, "
			"r.discord_notice_queued_at = CURRENT_TIMESTAMP(6) "
			"WHERE r.id = {} AND r.status = 'pending' AND r.requested_at > UNIX_TIMESTAMP() - {}",
			guild_id, reviewer_character_id, request_id, GuildPolicy::RequestReviewWindowSeconds())).RowsAffected() == 1;
	if (!saved || !query(record).Success() || !transaction.Commit()) {
		if (!disband) {
			LocalDeleteGuild(guild_id);
		}
		return false;
	}
	if (disband) {
		LocalDeleteGuild(guild_id);
		SendGuildDelete(guild_id);
		message = fmt::format("Disband request #{} approved. Guild {} has been disbanded.", request_id, guild_id);
	} else {
		m_guilds.at(guild_id)->raid_enabled = 1;
		SendGuildRefresh(guild_id, true, false, false, false);
		SendCharRefresh(GUILD_NONE, guild_id, character_id);
		message = fmt::format("Guild {} approved. '{}' has been created.", guild_id, name);
	}
	return true;
}

bool BaseGuildManager::ReviewPlayerGuildCreation(uint32 request_id, uint32 guild_id, uint32 reviewer_character_id,
                                                uint32 reviewer_account_id, bool approve, std::string& message)
{
	message = "There is no pending creation request with that request ID and guild ID.";
	if (request_id == 0 || guild_id < 2 || guild_id == GUILD_NONE || !ExpirePendingGuildRequests()) {
		return false;
	}
	auto result = m_db->QueryDatabase(fmt::format(
		"SELECT r.guild_name, r.character_id, r.account_id, r.ip, a.forum_id, LOWER(TRIM(a.forum_name)) "
		"FROM guild_creation_requests r LEFT JOIN account a ON a.id = r.account_id "
		"WHERE r.id = {} AND r.pending_guild_id = {} AND r.requested_at > UNIX_TIMESTAMP() - {}",
		request_id, guild_id, GuildPolicy::RequestReviewWindowSeconds()), false);
	if (!result.Success() || result.RowCount() != 1) {
		return false;
	}
	auto row = *result.begin();
	const auto character_id = Strings::ToUnsignedInt(row[1]);
	if (approve) {
		return ChangePlayerGuild(character_id, Strings::ToUnsignedInt(row[2]),
			Strings::ToUnsignedInt(row[3]), row[0], 0, message,
			request_id, reviewer_character_id, reviewer_account_id);
	}

	GuildChangeTransaction transaction(*m_db);
	if (!transaction) {
		return false;
	}
	const auto forum_id = row[4] ? std::max(0, std::atoi(row[4])) : 0;
	const auto forum_name = m_db->Escape(row[5] ? row[5] : "");
	auto rejected = m_db->QueryDatabase(fmt::format(
		"UPDATE guild_creation_requests r "
		"JOIN character_data c ON c.id = {} AND c.account_id = {} AND c.is_deleted = 0 "
		"JOIN account a ON a.id = c.account_id AND a.status >= {} "
		"CROSS JOIN (SELECT COUNT(*) AS total FROM guild_creation_requests WHERE status = 'pending') pending "
		"SET r.status = 'rejected', r.reviewed_at = UNIX_TIMESTAMP(), r.reviewer_character_id = c.id, "
		"r.review_notice_pending = 1, r.discord_notice_pending = 0, "
		"r.discord_review_notice_pending = 1, r.discord_pending_count = pending.total - 1, "
		"r.discord_notice_queued_at = CURRENT_TIMESTAMP(6) "
		"WHERE r.id = {} AND r.pending_guild_id = {} AND r.requested_at > UNIX_TIMESTAMP() - {} "
		"AND a.id <> r.account_id AND COALESCE({}, 0) = 0",
		reviewer_character_id, reviewer_account_id, static_cast<int>(AccountStatus::GMAdmin), request_id,
		guild_id, GuildPolicy::RequestReviewWindowSeconds(), ForumLinkCondition("a", forum_id, forum_name)), false);
	if (!rejected.Success() || rejected.RowsAffected() != 1) {
		message = "An independent GM administrator must review this request before it expires.";
		return false;
	}
	uint32 available_slots = 0;
	const auto released_id = _GetFreeGuildID(guild_id, 0, &available_slots);
	if (!released_id || (*released_id == guild_id && !QueueGuildSlotWarning(*m_db, available_slots)) ||
	    !transaction.Commit()) {
		return false;
	}
	SendCharRefresh(GUILD_NONE, 0, character_id);
	message = fmt::format("Guild creation request #{} for guild ID {} rejected.", request_id, guild_id);
	return true;
}

bool BaseGuildManager::ReviewPlayerGuildDisband(uint32 request_id, uint32 reviewer_character_id,
                                                uint32 reviewer_account_id, bool approve, std::string& message)
{
	message = "That guild disband request is no longer pending.";
	if (request_id == 0 || !ExpirePendingGuildRequests()) {
		return false;
	}
	if (!approve) {
		auto result = m_db->QueryDatabase(fmt::format(
			"UPDATE guild_disband_requests r "
			"JOIN character_data c ON c.id = {} AND c.account_id = {} AND c.is_deleted = 0 "
			"JOIN account a ON a.id = c.account_id AND a.status >= {} "
			"SET r.status = 'rejected', r.reviewed_at = UNIX_TIMESTAMP(), r.reviewer_character_id = c.id, "
			"r.discord_notice_pending = 0 WHERE r.id = {} AND r.status = 'pending' "
			"AND r.requested_at > UNIX_TIMESTAMP() - {}",
			reviewer_character_id, reviewer_account_id, static_cast<int>(AccountStatus::GMAdmin),
			request_id, GuildPolicy::RequestReviewWindowSeconds()), false);
		if (!result.Success() || result.RowsAffected() != 1) {
			return false;
		}
		message = fmt::format("Disband request #{} rejected.", request_id);
		return true;
	}

	auto result = m_db->QueryDatabase(fmt::format(
		"SELECT guild_id, character_id, account_id, ip FROM guild_disband_requests "
		"WHERE id = {} AND status = 'pending' AND requested_at > UNIX_TIMESTAMP() - {}",
		request_id, GuildPolicy::RequestReviewWindowSeconds()), false);
	if (!result.Success() || result.RowCount() != 1) {
		return false;
	}
	auto row = *result.begin();
	return ChangePlayerGuild(Strings::ToUnsignedInt(row[1]), Strings::ToUnsignedInt(row[2]),
		Strings::ToUnsignedInt(row[3]), "", Strings::ToUnsignedInt(row[0]), message,
		request_id, reviewer_character_id, reviewer_account_id);
}

bool BaseGuildManager::StaffSetGuildLeader(uint32 guild_id, uint32 leader_char_id, uint32 reviewer_character_id,
                                           uint32 reviewer_account_id, const std::string& reason, std::string& message)
{
	message = "The guild leader could not be changed. Please try again.";
	if (!m_db || guild_id <= 1 || guild_id == GUILD_NONE || leader_char_id == 0) {
		return false;
	}
	if (reason.empty()) {
		message = "Give the petition reference or a short reason.";
		return false;
	}
	GuildChangeTransaction transaction(*m_db);
	if (!transaction) {
		return false;
	}
	const auto query = [this](const std::string& sql) { return m_db->QueryDatabase(sql, false); };
	if (!StaffReviewerIsAdmin(*m_db, reviewer_character_id, reviewer_account_id)) {
		message = "Only a GM administrator can change guild ownership.";
		return false;
	}
	auto guild = query(fmt::format("SELECT name, leader FROM guilds WHERE id = {} FOR UPDATE", guild_id));
	if (!guild.Success()) {
		return false;
	}
	if (guild.RowCount() != 1) {
		message = fmt::format("Guild ID {} could not be found.", guild_id);
		return false;
	}
	const std::string guild_name = (*guild.begin())[0];
	const auto old_leader = Strings::ToUnsignedInt((*guild.begin())[1]);
	if (old_leader == leader_char_id) {
		message = "That character already leads this guild.";
		return false;
	}
	auto member = query(fmt::format(
		"SELECT c.name FROM guild_members gm JOIN character_data c ON c.id = gm.char_id AND c.is_deleted = 0 "
		"WHERE gm.char_id = {} AND gm.guild_id = {} FOR UPDATE", leader_char_id, guild_id));
	if (!member.Success()) {
		return false;
	}
	if (member.RowCount() != 1) {
		message = "The new leader must be an active member of this guild.";
		return false;
	}
	const std::string leader_name = (*member.begin())[0];
	auto other = query(fmt::format(
		"SELECT name FROM guilds WHERE leader = {} AND id <> {} AND id > 1 LIMIT 1", leader_char_id, guild_id));
	if (!other.Success()) {
		return false;
	}
	if (other.RowCount() != 0) {
		message = fmt::format("{} already leads '{}'.", leader_name, (*other.begin())[0]);
		return false;
	}
	// Staff may override one guild per forum account, but must see that they are doing so.
	auto forum_leader = query(fmt::format(
		"SELECT g.name FROM character_data nc JOIN account na ON na.id = nc.account_id "
		"JOIN guilds g ON g.id > 1 AND g.id <> {} "
		"LEFT JOIN character_data c ON c.id = g.leader "
		"JOIN account a ON a.id = COALESCE(c.account_id, NULLIF(g.leader_account_id, 0)) "
		"WHERE nc.id = {} AND {} LIMIT 1", guild_id, leader_char_id, LinkedAccountsCondition("na", "a")));
	if (!forum_leader.Success()) {
		return false;
	}

	const bool saved =
		query(fmt::format(
			"UPDATE guilds g JOIN character_data c ON c.id = {} "
			"SET g.leader = c.id, g.leader_account_id = c.account_id WHERE g.id = {}",
			leader_char_id, guild_id)).RowsAffected() == 1 &&
		query(fmt::format("UPDATE guild_members SET `rank` = {} WHERE char_id = {} AND guild_id = {}",
			GUILD_OFFICER, old_leader, guild_id)).Success() &&
		query(fmt::format("UPDATE guild_members SET `rank` = {} WHERE char_id = {} AND guild_id = {}",
			GUILD_LEADER, leader_char_id, guild_id)).Success() &&
		// The inactivity warning belongs to the previous leader.
		query(fmt::format("DELETE FROM guild_abandonment_notices WHERE guild_id = {}", guild_id)).Success() &&
		// A disband request from the previous leader no longer applies.
		query(fmt::format(
			"UPDATE guild_disband_requests SET status = 'rejected', reviewed_at = UNIX_TIMESTAMP(), "
			"reviewer_character_id = {}, discord_notice_pending = 0 WHERE guild_id = {} AND status = 'pending'",
			reviewer_character_id, guild_id)).Success() &&
		query(fmt::format(
			"INSERT INTO guild_staff_actions (guild_id, guild_name, action, old_leader_id, new_leader_id, "
			"reviewer_character_id, reason, acted_at) VALUES ({}, '{}', 'set_leader', {}, {}, {}, '{}', UNIX_TIMESTAMP())",
			guild_id, m_db->Escape(guild_name), old_leader, leader_char_id, reviewer_character_id,
			StaffReason(*m_db, reason))).Success() &&
		query(fmt::format(
			"UPDATE guild_orphan_warnings SET resolved_at = UNIX_TIMESTAMP(), discord_notice_pending = 0 "
			"WHERE guild_id = {} AND resolved_at IS NULL", guild_id)).Success();
	if (!saved || !transaction.Commit()) {
		return false;
	}

	// Apply the change live, not only in the database. Order matters: each zone first reloads the
	// two characters' ranks, then reloads the guild (new leader_char_id) and resends guild tags and
	// raid ranks for every member it holds, so no client is left showing the old leader.
	auto cached = m_guilds.find(guild_id);
	if (cached != m_guilds.end()) {
		cached->second->leader_char_id = leader_char_id;
	}
	SendCharRefresh(GUILD_NONE, guild_id, old_leader);
	SendCharRefresh(GUILD_NONE, guild_id, leader_char_id);
	SendGuildRefresh(guild_id, false, false, true, false);
	message = fmt::format("{} now leads '{}' ({}).", leader_name, guild_name, guild_id);
	if (forum_leader.RowCount() != 0) {
		message += fmt::format(" Note: {}'s forum account also leads '{}'.", leader_name, (*forum_leader.begin())[0]);
	}
	return true;
}

bool BaseGuildManager::StaffDisbandGuild(uint32 guild_id, uint32 reviewer_character_id, uint32 reviewer_account_id,
                                         const std::string& reason, std::string& message)
{
	message = "The guild could not be disbanded. Please try again.";
	if (!m_db || guild_id <= 1 || guild_id == GUILD_NONE) {
		return false;
	}
	if (reason.empty()) {
		message = "Give the petition reference or a short reason.";
		return false;
	}
	GuildChangeTransaction transaction(*m_db);
	if (!transaction) {
		return false;
	}
	const auto query = [this](const std::string& sql) { return m_db->QueryDatabase(sql, false); };
	if (!StaffReviewerIsAdmin(*m_db, reviewer_character_id, reviewer_account_id)) {
		message = "Only a GM administrator can disband a guild.";
		return false;
	}
	auto guild = query(fmt::format("SELECT name, leader FROM guilds WHERE id = {} FOR UPDATE", guild_id));
	if (!guild.Success()) {
		return false;
	}
	if (guild.RowCount() != 1) {
		message = fmt::format("Guild ID {} could not be found.", guild_id);
		return false;
	}
	const std::string guild_name = (*guild.begin())[0];
	const auto old_leader = Strings::ToUnsignedInt((*guild.begin())[1]);

	// Same independence rule as the player disband review.
	auto affiliated = query(fmt::format(
		"SELECT 1 FROM account ra JOIN guild_members gm ON gm.guild_id = {} "
		"JOIN character_data c ON c.id = gm.char_id JOIN account a ON a.id = c.account_id "
		"WHERE ra.id = {} AND {} LIMIT 1", guild_id, reviewer_account_id, LinkedAccountsCondition("ra", "a")));
	if (!affiliated.Success()) {
		return false;
	}
	if (affiliated.RowCount() != 0) {
		message = "A GM administrator with no characters in the guild must disband it.";
		return false;
	}
	if (!CheckGuildDisbandAssignment(*m_db, guild_id, message)) {
		return false;
	}
	const bool saved =
		query(fmt::format(
			"UPDATE guild_disband_requests SET status = 'approved', reviewed_at = UNIX_TIMESTAMP(), "
			"reviewer_character_id = {}, discord_notice_pending = 0 WHERE guild_id = {} AND status = 'pending'",
			reviewer_character_id, guild_id)).Success() &&
		DBDeleteGuild(guild_id) &&
		query(fmt::format(
			"INSERT INTO guild_staff_actions (guild_id, guild_name, action, old_leader_id, new_leader_id, "
			"reviewer_character_id, reason, acted_at) VALUES ({}, '{}', 'disband', {}, 0, {}, '{}', UNIX_TIMESTAMP())",
			guild_id, m_db->Escape(guild_name), old_leader, reviewer_character_id,
			StaffReason(*m_db, reason))).Success() &&
		query(fmt::format(
			"UPDATE guild_orphan_warnings SET resolved_at = UNIX_TIMESTAMP(), discord_notice_pending = 0 "
			"WHERE guild_id = {} AND resolved_at IS NULL", guild_id)).Success();
	if (!saved || !transaction.Commit()) {
		return false;
	}
	LocalDeleteGuild(guild_id);
	SendGuildDelete(guild_id);
	message = fmt::format("Guild '{}' ({}) has been disbanded by staff.", guild_name, guild_id);
	return true;
}

bool BaseGuildManager::CheckGuildLeaders()
{
	if (!m_db) {
		return false;
	}
	GuildChangeTransaction transaction(*m_db);
	if (!transaction) {
		return false;
	}
	const auto query = [this](const std::string& sql) { return m_db->QueryDatabase(sql, false).Success(); };
	return
		// Keep the last known leader account current, including after character transfers.
		query(
			"UPDATE guilds g JOIN character_data c ON c.id = g.leader "
			"SET g.leader_account_id = c.account_id WHERE g.id > 1 AND g.leader_account_id <> c.account_id") &&
		// Record guilds whose leader character is missing, deleted or no longer a member. A guild that was resolved
		// and becomes orphaned again is reopened and posted again.
		query(
			"INSERT INTO guild_orphan_warnings (guild_id, leader_id, first_seen) "
			"SELECT g.id, g.leader, UNIX_TIMESTAMP() FROM guilds g "
			"LEFT JOIN character_data c ON c.id = g.leader "
			"LEFT JOIN guild_members gm ON gm.char_id = g.leader AND gm.guild_id = g.id "
			"WHERE g.id > 1 AND (c.id IS NULL OR c.is_deleted <> 0 OR gm.char_id IS NULL) "
			"ON DUPLICATE KEY UPDATE "
			"discord_notice_pending = IF(resolved_at IS NULL, discord_notice_pending, 1), "
			"first_seen = IF(resolved_at IS NULL, first_seen, VALUES(first_seen)), "
			"resolved_at = NULL") &&
		// Close warnings for guilds that were fixed outside the staff commands.
		query(
			"UPDATE guild_orphan_warnings w LEFT JOIN guilds g ON g.id = w.guild_id "
			"LEFT JOIN character_data c ON c.id = g.leader AND c.is_deleted = 0 "
			"LEFT JOIN guild_members gm ON gm.char_id = g.leader AND gm.guild_id = g.id "
			"SET w.resolved_at = UNIX_TIMESTAMP(), w.discord_notice_pending = 0 "
			"WHERE w.resolved_at IS NULL AND (g.id IS NULL OR g.leader <> w.leader_id OR "
			"(c.id IS NOT NULL AND gm.char_id IS NOT NULL))") &&
		transaction.Commit();
}

bool BaseGuildManager::CheckGuildActivity(std::vector<GuildAbandonmentBroadcast>& broadcasts, std::string* skip_reason)
{
	if (skip_reason) {
		*skip_reason = "Database evaluation failed.";
	}
	if (!m_db) {
		return false;
	}
	const auto query = [this](const std::string& sql) { return m_db->QueryDatabase(sql, false); };

	// One baseline per guild character per day; the first sample of the day is kept.
	if (!query(
		"INSERT IGNORE INTO character_activity_daily (character_id, day, time_played, exp, aa_exp, aa_points_spent, level) "
		"SELECT c.id, UNIX_TIMESTAMP() DIV 86400, c.time_played, c.exp, c.aa_exp, c.aa_points_spent, c.level "
		"FROM guild_members gm JOIN character_data c ON c.id = gm.char_id AND c.is_deleted = 0 "
		"WHERE gm.guild_id > 1").Success() ||
		!query(fmt::format("DELETE FROM character_activity_daily WHERE day < UNIX_TIMESTAMP() DIV 86400 - {}",
			static_cast<int64>(GuildPolicy::ActivityWindowDays()) + 1)).Success() ||
		!query(fmt::format("DELETE FROM guild_instance_boss_kills WHERE killed_at < UNIX_TIMESTAMP() - {}",
			static_cast<int64>(GuildPolicy::ShellWindowDays()) * GuildAbandonmentDay)).Success()) {
		return false;
	}

	// A disabled or shortened required event stream must not be interpreted as inactivity.
	// Baselines are still sampled above, so a temporary logging outage cannot erase playtime history.
	auto event_settings = query(fmt::format(
		"SELECT COUNT(*) FROM player_event_log_settings WHERE id IN ({}) "
		"AND event_enabled = 1 AND (retention_days = 0 OR retention_days >= {})",
		GuildActivityRequiredLogTypes, GuildPolicy::ActivityWindowDays()));
	if (!event_settings.Success() || event_settings.RowCount() != 1 ||
		Strings::ToUnsignedInt((*event_settings.begin())[0]) != GuildActivityRequiredLogTypeCount) {
		const auto reason = fmt::format("Required player event logs are disabled or retained for less than {} days.", GuildPolicy::ActivityWindowDays());
		if (skip_reason) {
			*skip_reason = reason;
		}
		Log(Logs::General, Logs::Guilds, "Guild activity check skipped: %s", reason.c_str());
		return false;
	}

	// The oldest retained zoning row must cover the configured activity window minus one day, and the
	// event pipeline must still be producing zoning rows in the last 24 hours.
	auto continuity = query(fmt::format(
		"SELECT COALESCE((SELECT MIN(created_at) FROM player_event_logs FORCE INDEX (event_created_at) "
		"WHERE event_type_id = {0}) <= NOW() - INTERVAL {1} DAY, 0), "
		"EXISTS (SELECT 1 FROM player_event_logs FORCE INDEX (event_created_at) "
		"WHERE event_type_id = {0} AND created_at >= NOW() - INTERVAL 1 DAY AND created_at <= NOW())",
		GuildActivityZoningEvent, GuildPolicy::ActivityWindowDays() - 1));
	if (!continuity.Success() || continuity.RowCount() != 1 ||
		Strings::ToUnsignedInt((*continuity.begin())[0]) == 0 ||
		Strings::ToUnsignedInt((*continuity.begin())[1]) == 0) {
		if (skip_reason) {
			*skip_reason = "Player event logs do not cover the activity window or have stopped arriving.";
		}
		Log(Logs::General, Logs::Guilds, "Guild activity check skipped: player event logs do not cover the activity window or have stopped arriving.");
		return false;
	}

	// Active forum accounts (alts on one forum account count once) and boss kill mix per guild.
	auto guilds = query(fmt::format(
		"SELECT g.id, g.name, s.guild_id IS NULL, COALESCE(s.eligible, 0), COALESCE(s.shell_flag, 0), "
		"COALESCE(act.accounts, 0), COALESCE(k.kills, 0), COALESCE(k.participants, 0), COALESCE(k.host_members, 0), "
		"EXISTS (SELECT 1 FROM account fa WHERE fa.force_guild_id = g.id) "
		"FROM guilds g "
		"LEFT JOIN guild_activity_status s ON s.guild_id = g.id "
		"LEFT JOIN ("
		"SELECT gm.guild_id, COUNT(DISTINCT IF(a.forum_id > 0, CONCAT('f', a.forum_id), "
		"IF(TRIM(COALESCE(a.forum_name, '')) <> '', CONCAT('n', LOWER(TRIM(a.forum_name))), CONCAT('a', a.id)))) AS accounts "
		"FROM guild_members gm "
		"JOIN character_data c ON c.id = gm.char_id AND c.is_deleted = 0 AND c.level >= {0} "
		"JOIN account a ON a.id = c.account_id "
		"JOIN (SELECT character_id, MIN(day) AS first_day FROM character_activity_daily "
		"WHERE day >= UNIX_TIMESTAMP() DIV 86400 - {1} GROUP BY character_id) f ON f.character_id = c.id "
		"JOIN character_activity_daily b ON b.character_id = c.id AND b.day = f.first_day "
		"LEFT JOIN (SELECT character_id FROM player_event_logs FORCE INDEX (event_created_at) "
		"WHERE event_type_id IN ({3}) AND created_at >= NOW() - INTERVAL {1} DAY "
		"GROUP BY character_id HAVING TIMESTAMPDIFF(HOUR, MIN(created_at), MAX(created_at)) >= {4}) ev ON ev.character_id = c.id "
		"WHERE gm.guild_id > 1 AND c.time_played >= b.time_played + {2} "
		"AND (c.exp <> b.exp OR c.aa_exp <> b.aa_exp OR c.aa_points_spent <> b.aa_points_spent OR c.level <> b.level OR ev.character_id IS NOT NULL) "
		"GROUP BY gm.guild_id) act ON act.guild_id = g.id "
		"LEFT JOIN (SELECT guild_id, COUNT(*) AS kills, SUM(participants) AS participants, SUM(host_members) AS host_members "
		"FROM guild_instance_boss_kills GROUP BY guild_id) k ON k.guild_id = g.id "
		"WHERE g.id > 1",
		GuildPolicy::ActivityMinLevel(), GuildPolicy::ActivityWindowDays(), GuildPolicy::ActivityMinMinutes(),
		GuildActivityEventTypes, GuildPolicy::ActivityEventMinSpreadHours()));
	if (!guilds.Success()) {
		return false;
	}

	const auto now = static_cast<uint32>(time(nullptr));
	for (auto row : guilds) {
		const auto guild_id = Strings::ToUnsignedInt(row[0]);
		const std::string guild_name = row[1] ? row[1] : "";
		const bool new_row = Strings::ToUnsignedInt(row[2]) != 0;
		const bool was_eligible = Strings::ToUnsignedInt(row[3]) != 0;
		const bool was_shell = Strings::ToUnsignedInt(row[4]) != 0;
		const auto accounts = Strings::ToUnsignedInt(row[5]);
		const auto kills = Strings::ToUnsignedInt(row[6]);
		const auto participants = Strings::ToUnsignedInt(row[7]);
		const auto host_members = Strings::ToUnsignedInt(row[8]);

		// Server-assigned guilds are staff-run and exempt, as they are from abandonment.
		const bool server_assigned = Strings::ToUnsignedInt(row[9]) != 0;
		const bool eligible = accounts >= GuildPolicy::ActivityMinAccounts() || server_assigned;
		const bool shell = kills >= GuildPolicy::ShellMinKills() && participants > 0 &&
			static_cast<uint64>(host_members) * 100 < static_cast<uint64>(participants) * GuildPolicy::ShellMinMemberPercent();
		const bool changed = !new_row && (eligible != was_eligible || shell != was_shell);

		if (!query(fmt::format(
			"INSERT INTO guild_activity_status (guild_id, active_accounts, eligible, shell_flag, boss_kills, "
			"boss_participants, boss_host_members, checked_at, changed_at, discord_notice_pending) "
			"SELECT {0}, {1}, {2}, {3}, {4}, {5}, {6}, {7}, {7}, 0 FROM guilds WHERE id = {0} "
			"ON DUPLICATE KEY UPDATE active_accounts = {1}, eligible = {2}, shell_flag = {3}, boss_kills = {4}, "
			"boss_participants = {5}, boss_host_members = {6}, checked_at = {7}, "
			// Staff get the weekly report instead of a post per change.
			"changed_at = IF({8}, {7}, changed_at), discord_notice_pending = 0",
			guild_id, accounts, eligible ? 1 : 0, shell ? 1 : 0, kills, participants, host_members, now,
			changed ? 1 : 0)).Success()) {
			return false;
		}

		if (RuleB(Quarm, EnableGuildActivityGate) && !new_row && eligible != was_eligible) {
			broadcasts.push_back({guild_id, eligible
				? fmt::format("Druzzil Ro's voice echoes in your mind. 'The thread of {} has grown strong again. Your guild's planar instances are open.'", guild_name)
				: fmt::format("Druzzil Ro's voice echoes in your mind. 'The thread of {} has grown thin. Your guild's planar instances are sealed until at least {} members on separate accounts, level {} or higher, have each played {} minutes and demonstrated activity in the last {} days.'",
					guild_name, GuildPolicy::ActivityMinAccounts(), GuildPolicy::ActivityMinLevel(), GuildPolicy::ActivityMinMinutes(), GuildPolicy::ActivityWindowDays())});
		}
	}
	if (skip_reason) {
		skip_reason->clear();
	}
	return true;
}

bool BaseGuildManager::StaffSetGuildAbandonment(uint32 guild_id, uint32 reviewer_character_id,
	uint32 reviewer_account_id, const std::string& mode, std::string& message)
{
	if (!m_db || guild_id <= 1 || guild_id == GUILD_NONE ||
		(mode != "on" && mode != "off" && mode != "status")) {
		message = "Invalid guild or abandonment mode.";
		return false;
	}
	GuildChangeTransaction transaction(*m_db);
	if (!transaction || !StaffReviewerIsAdmin(*m_db, reviewer_character_id, reviewer_account_id)) {
		message = "Only a GM administrator can manage the guild inactivity timer.";
		return false;
	}
	auto guild = m_db->QueryDatabase(fmt::format(
		"SELECT g.name, g.abandonment_started_at, EXISTS(SELECT 1 FROM account a WHERE a.force_guild_id = g.id) "
		"FROM guilds g WHERE g.id = {} FOR UPDATE", guild_id), false);
	if (!guild.Success() || guild.RowCount() != 1) {
		message = "Guild could not be found.";
		return false;
	}
	auto row = *guild.begin();
	const std::string name = row[0];
	const bool enabled = Strings::ToUnsignedInt(row[1]) != 0;
	if (Strings::ToUnsignedInt(row[2]) != 0) {
		message = "Server-assigned guilds are exempt from abandonment.";
		return false;
	}
	if (mode == "status" || (mode == "on" && enabled) || (mode == "off" && !enabled)) {
		message = fmt::format("The inactivity timer for {} ({}) is {}.", name, guild_id, enabled ? "enabled" : "disabled");
		return transaction.Commit();
	}
	const auto timestamp = mode == "on" ? "UNIX_TIMESTAMP()" : "0";
	if (!m_db->QueryDatabase(fmt::format(
			"UPDATE guilds SET abandonment_started_at = {} WHERE id = {}", timestamp, guild_id), false).Success() ||
		!m_db->QueryDatabase(fmt::format(
			"DELETE FROM guild_abandonment_notices WHERE guild_id = {}", guild_id), false).Success() ||
		!transaction.Commit()) {
		message = "Unable to change the guild inactivity timer.";
		return false;
	}
	message = fmt::format("The inactivity timer for {} ({}) is now {}.", name, guild_id,
		mode == "on" ? "enabled from today" : "disabled");
	return true;
}

bool BaseGuildManager::CheckGuildAbandonment(std::vector<GuildAbandonmentBroadcast>& broadcasts)
{
	if (!m_db) {
		return false;
	}
	if (!RuleB(Quarm, EnableGuildAutomaticAbandonment)) {
		return true;
	}
	const auto query = [this](const std::string& sql) { return m_db->QueryDatabase(sql, false); };
	// Inactive days run from the canonical leader's last login; an orphaned guild runs from
	// when the orphan was first seen. Guild 1 and server-assigned guilds are exempt.
	// The timer is opt-in. A GM activation establishes the earliest possible start
	// of the canonical leader's inactivity clock.
	const std::string clock_sql =
		"SELECT g.id, g.name, g.leader, COALESCE(c.name, CONCAT('Character ID ', g.leader)), "
		"GREATEST(COALESCE(IF(c.id IS NULL OR c.is_deleted <> 0, COALESCE(w.first_seen, UNIX_TIMESTAMP()), c.last_login), 0), "
		"g.abandonment_started_at), "
		"COALESCE(n.stage, 0), g.abandonment_started_at, COALESCE(n.leader_last_login, 0) "
		"FROM guilds g "
		"LEFT JOIN character_data c ON c.id = g.leader "
		"LEFT JOIN guild_orphan_warnings w ON w.guild_id = g.id AND w.leader_id = g.leader AND w.resolved_at IS NULL "
		"LEFT JOIN guild_abandonment_notices n ON n.guild_id = g.id "
		"WHERE g.id > 1 AND g.abandonment_started_at > 0 "
		"AND NOT EXISTS (SELECT 1 FROM account fa WHERE fa.force_guild_id = g.id)";
	auto guilds = query(clock_sql);
	if (!guilds.Success()) {
		return false;
	}

	const auto now = static_cast<uint32>(time(nullptr));
	const auto inactivity_days = GuildPolicy::AbandonmentDays();
	const auto delete_days = inactivity_days + 1;
	std::vector<uint32> expired;
	for (auto row : guilds) {
		const auto guild_id = Strings::ToUnsignedInt(row[0]);
		const std::string guild_name = row[1] ? row[1] : "";
		const auto leader_id = Strings::ToUnsignedInt(row[2]);
		const std::string leader_name = row[3] ? row[3] : "";
		const auto last_login = Strings::ToUnsignedInt(row[4]);
		const auto stage = Strings::ToUnsignedInt(row[5]);
		const auto started_at = Strings::ToUnsignedInt(row[6]);
		const auto previous_notice_clock = Strings::ToUnsignedInt(row[7]);
		const auto days = last_login != 0 && now > last_login ? (now - last_login) / GuildAbandonmentDay : 0;

		if (days >= delete_days) {
			expired.push_back(guild_id);
			continue;
		}

		uint32 new_stage = 0;
		for (const auto offset : GuildAbandonmentWarningOffsets) {
			const auto threshold = GuildPolicy::AbandonmentWarningDay(inactivity_days, offset);
			if (days >= threshold) {
				new_stage = threshold;
			}
		}

		if (new_stage == 0) {
			if (stage != 0 && query(fmt::format(
				"DELETE FROM guild_abandonment_notices WHERE guild_id = {}", guild_id)).RowsAffected() == 1 &&
				previous_notice_clock != last_login) {
				broadcasts.push_back({guild_id, fmt::format(
					"{} has returned. {} is no longer at risk of being disbanded.", leader_name, guild_name)});
			}
			continue;
		}
		if (new_stage == stage) {
			continue;
		}
		// Record the stage first; broadcast only if this check is the one that moved it.
		const bool notify_staff = new_stage == GuildPolicy::AbandonmentWarningDay(inactivity_days, 20) ||
			new_stage == GuildPolicy::AbandonmentWarningDay(inactivity_days, 5);
		auto moved = query(fmt::format(
			"INSERT INTO guild_abandonment_notices (guild_id, leader_id, leader_last_login, stage, stage_at, discord_notice_pending) "
			"SELECT {0}, {1}, {2}, {3}, UNIX_TIMESTAMP(), {4} FROM guilds "
			"WHERE id = {0} AND abandonment_started_at = {5} "
			"ON DUPLICATE KEY UPDATE leader_id = VALUES(leader_id), leader_last_login = VALUES(leader_last_login), "
			"discord_notice_pending = IF(stage <> VALUES(stage), VALUES(discord_notice_pending), discord_notice_pending), "
			"stage_at = IF(stage <> VALUES(stage), VALUES(stage_at), stage_at), stage = VALUES(stage)",
			guild_id, leader_id, last_login, new_stage, notify_staff ? 1 : 0, started_at));
		if (!moved.Success() || moved.RowsAffected() == 0) {
			continue;
		}
		const auto days_left = delete_days - new_stage;
		broadcasts.push_back({guild_id, fmt::format(
			"Your guild leader {} has not entered Norrath for {} days. If they do not return, or an officer does not "
			"petition a GM for ownership, {} will be disbanded and all members removed in {} day{}.",
			leader_name, new_stage, guild_name, days_left, days_left == 1 ? "" : "s")});
	}

	for (const auto guild_id : expired) {
		GuildChangeTransaction transaction(*m_db);
		if (!transaction) {
			return false;
		}
		// Re-check under the lock: the leader may have logged in or been replaced.
		auto guild = query(fmt::format(
			"SELECT g.name, g.leader FROM guilds g LEFT JOIN character_data c ON c.id = g.leader "
			"LEFT JOIN guild_orphan_warnings w ON w.guild_id = g.id AND w.leader_id = g.leader AND w.resolved_at IS NULL "
			"WHERE g.id = {} AND g.abandonment_started_at > 0 "
			"AND NOT EXISTS (SELECT 1 FROM rule_values WHERE rule_name = 'Quarm:EnableGuildAutomaticAbandonment' "
			"AND LOWER(TRIM(rule_value)) IN ('false','0','off','no')) "
			"AND NOT EXISTS (SELECT 1 FROM account fa WHERE fa.force_guild_id = g.id) "
			"AND NULLIF(GREATEST(COALESCE(IF(c.id IS NULL OR c.is_deleted <> 0, COALESCE(w.first_seen, UNIX_TIMESTAMP()), "
			"c.last_login), 0), g.abandonment_started_at), 0) "
			"<= UNIX_TIMESTAMP() - GREATEST({}, "
			"(GREATEST(1, COALESCE((SELECT CAST(rv.rule_value AS SIGNED) FROM rule_values rv "
			"WHERE rv.ruleset_id = {} AND rv.rule_name = 'Quarm:GuildAbandonmentDays' LIMIT 1), "
			"(SELECT CAST(rv.rule_value AS SIGNED) FROM rule_values rv JOIN rule_sets rs ON rs.ruleset_id = rv.ruleset_id "
			"WHERE rs.name = 'default' AND rv.rule_name = 'Quarm:GuildAbandonmentDays' LIMIT 1), {})) + 1) * {}) FOR UPDATE",
			guild_id, static_cast<uint64>(delete_days) * GuildAbandonmentDay,
			RuleManager::Instance()->GetActiveRulesetID(), inactivity_days, GuildAbandonmentDay));
		if (!guild.Success() || guild.RowCount() != 1) {
			continue;
		}
		const std::string guild_name = (*guild.begin())[0];
		const auto old_leader = Strings::ToUnsignedInt((*guild.begin())[1]);
		const bool saved =
			query(fmt::format(
				"UPDATE guild_disband_requests SET status = 'approved', reviewed_at = UNIX_TIMESTAMP(), "
				"reviewer_character_id = 0, discord_notice_pending = 0 WHERE guild_id = {} AND status = 'pending'",
				guild_id)).Success() &&
			DBDeleteGuild(guild_id) &&
			query(fmt::format(
				"INSERT INTO guild_staff_actions (guild_id, guild_name, action, old_leader_id, new_leader_id, "
				"reviewer_character_id, reason, acted_at) VALUES ({}, '{}', 'abandoned', {}, 0, 0, "
				"'Abandoned: leader inactive {} days', UNIX_TIMESTAMP())",
				guild_id, m_db->Escape(guild_name), old_leader, delete_days)).Success() &&
			query(fmt::format(
				"UPDATE guild_orphan_warnings SET resolved_at = UNIX_TIMESTAMP(), discord_notice_pending = 0 "
				"WHERE guild_id = {} AND resolved_at IS NULL", guild_id)).Success();
		if (!saved || !transaction.Commit()) {
			LogError("Could not delete abandoned guild [{}].", guild_id);
			continue;
		}
		LogInfo("Deleted abandoned guild [{}] ({}).", guild_name, guild_id);
		LocalDeleteGuild(guild_id);
		SendGuildDelete(guild_id);
	}
	return true;
}

bool BaseGuildManager::SweepDeletedGuildState(const std::set<uint32>& running_guild_ids)
{
	if (!m_db) {
		return false;
	}
	const auto cap = RuleI(Guild, MaxGuilds);
	auto leftovers = m_db->QueryDatabase(fmt::format(
		"SELECT x.id FROM ("
		"SELECT zone_guild_id AS id FROM character_corpses WHERE zone_guild_id >= 2 AND zone_guild_id < {0} "
		"UNION SELECT e_zone_guild_id FROM character_data WHERE e_zone_guild_id >= 2 AND e_zone_guild_id < {0} "
		"UNION SELECT guild_id FROM respawn_times WHERE guild_id >= 2 AND guild_id < {0} "
		"UNION SELECT instance_id FROM spawn_condition_values WHERE instance_id >= 2 AND instance_id < {0} "
		"UNION SELECT zone_guild_id FROM character_corpses_backup WHERE zone_guild_id >= 2 AND zone_guild_id < {0} "
		"UNION SELECT guild_id FROM guild_activity_status WHERE guild_id >= 2 AND guild_id < {0} "
		"UNION SELECT guild_id FROM guild_instance_boss_kills WHERE guild_id >= 2 AND guild_id < {0} "
		"UNION SELECT CAST(value AS UNSIGNED) FROM quest_globals WHERE name LIKE 'time!_guild!_%' ESCAPE '!') x "
		"WHERE x.id >= 2 AND x.id < {0} AND NOT EXISTS (SELECT 1 FROM guilds g WHERE g.id = x.id) "
		"AND NOT EXISTS (SELECT 1 FROM guild_creation_requests r WHERE r.pending_guild_id = x.id) "
		"AND (EXISTS (SELECT 1 FROM guild_staff_actions s WHERE s.guild_id = x.id AND s.action IN ('disband','abandoned')) "
		"OR EXISTS (SELECT 1 FROM guild_self_service h WHERE h.guild_id = x.id AND h.action = 'disband'))", cap), false);
	if (!leftovers.Success()) {
		return false;
	}
	for (auto row : leftovers) {
		const auto guild_id = Strings::ToUnsignedInt(row[0]);
		if (running_guild_ids.count(guild_id) != 0) {
			continue; // Its instance is still up; it may still save corpses or timers.
		}
		GuildChangeTransaction transaction(*m_db);
		if (!transaction) {
			return false;
		}
		auto still_free = m_db->QueryDatabase(fmt::format(
			"SELECT 1 FROM guilds WHERE id = {0} UNION ALL "
			"SELECT 1 FROM guild_creation_requests WHERE pending_guild_id = {0}", guild_id), false);
		if (!still_free.Success() || still_free.RowCount() != 0) {
			continue;
		}
		if (!PurgeRetiredGuildNonTransactionalState(*m_db, guild_id) ||
			!PurgeGuildIdState(*m_db, guild_id) || !transaction.Commit()) {
			LogError("Could not clear leftover instance state for guild ID [{}].", guild_id);
			continue;
		}
		LogInfo("Cleared leftover instance state for deleted guild ID [{}].", guild_id);
	}
	return true;
}

std::string BaseGuildManager::GetGuildAbandonmentNotice(uint32 guild_id)
{
	if (!m_db || guild_id <= 1 || guild_id == GUILD_NONE || !RuleB(Quarm, EnableGuildAutomaticAbandonment)) {
		return {};
	}
	auto notice = m_db->QueryDatabase(fmt::format(
		"SELECT n.stage, g.name, COALESCE(c.name, CONCAT('Character ID ', g.leader)) "
		"FROM guild_abandonment_notices n JOIN guilds g ON g.id = n.guild_id "
		"LEFT JOIN character_data c ON c.id = g.leader "
		"WHERE n.guild_id = {} AND n.leader_id = g.leader AND g.abandonment_started_at > 0 "
		"AND (c.id IS NULL OR c.is_deleted <> 0 OR GREATEST(c.last_login, g.abandonment_started_at) = n.leader_last_login) "
		"AND NOT EXISTS (SELECT 1 FROM account a WHERE a.force_guild_id = g.id)", guild_id), false);
	if (!notice.Success() || notice.RowCount() != 1) {
		return {};
	}
	auto row = *notice.begin();
	const auto stage = Strings::ToUnsignedInt(row[0]);
	const auto delete_days = GuildPolicy::AbandonmentDeleteDays();
	const auto days_left = stage < delete_days ? delete_days - stage : 1;
	return fmt::format(
		"Your guild leader {} has not entered Norrath for {} days. If they do not return, or an officer does not "
		"petition a GM for ownership, {} will be disbanded and all members removed in {} day{}.",
		row[2], stage, row[1], days_left, days_left == 1 ? "" : "s");
}

bool BaseGuildManager::RenameGuild(uint32 guild_id, const char* name) {
	if (!m_db || !name || !GuildNameError(*m_db, name).empty() || !DBRenameGuild(guild_id, name)) {
		return false;
	}

	SendGuildRefresh(guild_id, true, false, false, false);

	return(true);
}

bool BaseGuildManager::SetGuildLeader(uint32 guild_id, uint32 leader_char_id) {
	//get old leader first.
	std::map<uint32, GuildInfo *>::const_iterator res;
	res = m_guilds.find(guild_id);
	if(res == m_guilds.end())
		return(false);
	GuildInfo *info = res->second;
	uint32 old_leader = info->leader_char_id;

	if(!DBSetGuildLeader(guild_id, leader_char_id))
		return(false);

	SendGuildRefresh(guild_id, false, false, false, false);
	SendCharRefresh(GUILD_NONE, guild_id, old_leader);
	SendCharRefresh(GUILD_NONE, guild_id, leader_char_id);

	return(true);
}

bool BaseGuildManager::SetGuildMOTD(uint32 guild_id, const char* motd, const char *setter) {
	if(!DBSetGuildMOTD(guild_id, motd, setter))
		return(false);

	SendGuildRefresh(guild_id, false, true, false, false);

	return(true);
}

bool BaseGuildManager::SetGuildRaidEnabled(uint32 guild_id, uint8 raid_enabled) {
	if (!DBSetGuildRaidEnabled(guild_id, raid_enabled))
		return(false);

	SendGuildRefresh(guild_id, false, true, false, false);

	return(true);
}


bool BaseGuildManager::SetGuild(uint32 charid, uint32 guild_id, uint8 rank) {
	if(rank > GUILD_MAX_RANK && guild_id != GUILD_NONE)
		return(false);

	//lookup their old guild, if they had one.
	uint32 old_guild = GUILD_NONE;
	CharGuildInfo gci;
	if(GetCharInfo(charid, gci)) {
		old_guild = gci.guild_id;
	}

	if(!DBSetGuild(charid, guild_id, rank))
		return(false);

	SendCharRefresh(old_guild, guild_id, charid);

	return(true);
}

//changes rank, but not guild.
bool BaseGuildManager::SetGuildRank(uint32 charid, uint8 rank) {
	if(rank > GUILD_MAX_RANK)
		return(false);

	const auto guild_id = GetGuildIDByCharacterID(charid);
	if (guild_id == GUILD_NONE || !DBSetGuildRank(charid, rank)) {
		return false;
	}

	SendCharRefresh(guild_id, guild_id, charid);
	SendGuildRefresh(guild_id, false, false, true, false);
	return true;
}


bool BaseGuildManager::SetBankerFlag(uint32 charid, bool is_banker) {
	if(!DBSetBankerFlag(charid, is_banker))
		return(false);

	SendRankUpdate(charid);

	return(true);
}

bool BaseGuildManager::ForceRankUpdate(uint32 charid) {
	SendRankUpdate(charid);
	return(true);
}

bool BaseGuildManager::SetAltFlag(uint32 charid, bool is_alt)
{
	if(!DBSetAltFlag(charid, is_alt))
		return(false);

	SendRankUpdate(charid);

	return(true);
}

bool BaseGuildManager::SetPublicNote(uint32 charid, const char *note) {
	if(!DBSetPublicNote(charid, note))
		return(false);

	SendCharRefresh(GUILD_NONE, 0, charid);

	return(true);
}

uint32 BaseGuildManager::DBCreateGuild(const char* name, uint32 leader, uint32 new_id) {
	if(new_id == GUILD_NONE)
		return(GUILD_NONE);

	//now make the guild record in our local manager.
	//this also sets up the default ranks for us.
	_CreateGuild(new_id, name, leader, 0, "", "", "", "", 0);

	//now store the resulting guild setup into the DB.
	if(!_StoreGuildDB(new_id)) {
		Log(Logs::Detail, Logs::Guilds, "Could not store new guild.");
		LocalDeleteGuild(new_id);
		return GUILD_NONE;
	}
	// Remember the leader's game account so the guild still has an owner if the
	// leader character row is ever lost.
	if (!m_db->QueryDatabase(fmt::format(
		"UPDATE guilds g JOIN character_data c ON c.id = g.leader "
		"SET g.leader_account_id = c.account_id WHERE g.id = {}", new_id), false).Success()) {
		LocalDeleteGuild(new_id);
		return GUILD_NONE;
	}

	Log(Logs::Detail, Logs::Guilds, "Created guild %d in the database.", new_id);

	return(new_id);
}

// Every delete path (player disband, staff disband, abandonment) removes all members and
// frees the ID. Call inside a GuildChangeTransaction.
bool BaseGuildManager::DBDeleteGuild(uint32 guild_id)
{
	// Guild 1 (public PvP) is permanent. No path may delete it.
	if (guild_id <= 1 || guild_id == GUILD_NONE) {
		LogError("Refused to delete protected guild ID [{}].", guild_id);
		return false;
	}
	return m_db->QueryDatabase(fmt::format("DELETE FROM guild_members WHERE guild_id = {}", guild_id), false).Success() &&
		m_db->QueryDatabase(fmt::format("DELETE FROM guild_ranks WHERE guild_id = {}", guild_id), false).Success() &&
		m_db->QueryDatabase(fmt::format("DELETE FROM guilds WHERE id = {}", guild_id), false).Success() &&
		m_db->QueryDatabase(fmt::format("DELETE FROM guild_abandonment_notices WHERE guild_id = {}", guild_id), false).Success() &&
		PurgeGuildIdState(*m_db, guild_id);
}

bool BaseGuildManager::DBRenameGuild(uint32 guild_id, const char* name) {
	if(m_db == nullptr) {
		Log(Logs::Detail, Logs::Guilds, "Requested to rename guild %d when we have no database object.", guild_id);
		return false;
	}

	std::map<uint32, GuildInfo *>::const_iterator res;
	res = m_guilds.find(guild_id);
	if(res == m_guilds.end())
		return false;
	GuildInfo *info = res->second;

	//escape our strings.
	uint32 len = strlen(name);
	auto esc = new char[len * 2 + 1];
	m_db->DoEscapeString(esc, name, len);

	//insert the new `guilds` entry
	std::string query = StringFormat("UPDATE guilds SET name='%s' WHERE id=%d", esc, guild_id);
	auto results = m_db->QueryDatabase(query);

	if (!results.Success())
	{
		Log(Logs::Detail, Logs::Guilds, "Error renaming guild %d '%s': %s", guild_id, query.c_str(), results.Success());
		safe_delete_array(esc);
		return false;
	}
	safe_delete_array(esc);

	Log(Logs::Detail, Logs::Guilds, "Renamed guild %s (%d) to %s in database.", info->name.c_str(), guild_id, name);

	info->name = name;	//update our local record.

	return true;
}

bool BaseGuildManager::DBSetGuildLeader(uint32 guild_id, uint32 leader) {
	if(m_db == nullptr) {
		Log(Logs::Detail, Logs::Guilds, "Requested to set the leader for guild %d when we have no database object.", guild_id);
		return false;
	}

	std::map<uint32, GuildInfo *>::const_iterator res;
	res = m_guilds.find(guild_id);
	if(res == m_guilds.end())
		return false;
	GuildInfo *info = res->second;

	//insert the new `guilds` entry
	std::string query = StringFormat(
		"UPDATE guilds g LEFT JOIN character_data c ON c.id = %u "
		"SET g.leader = %u, g.leader_account_id = COALESCE(c.account_id, g.leader_account_id) WHERE g.id = %u",
		leader, leader, guild_id);
	auto results = m_db->QueryDatabase(query);

	if (!results.Success())
	{
		return false;
	}

	//set the old leader to officer
	if(!DBSetGuildRank(info->leader_char_id, GUILD_OFFICER))
		return false;
	//set the new leader to leader
	if(!DBSetGuildRank(leader, GUILD_LEADER))
		return false;

	Log(Logs::Detail, Logs::Guilds, "Set guild leader for guild %d to %d in the database", guild_id, leader);

	info->leader_char_id = leader;	//update our local record.

	return true;
}

bool BaseGuildManager::DBSetGuildMOTD(uint32 guild_id, const char* motd, const char *setter) {
	if(m_db == nullptr) {
		Log(Logs::Detail, Logs::Guilds, "Requested to set the MOTD for guild %d when we have no database object.", guild_id);
		return(false);
	}

	std::map<uint32, GuildInfo *>::const_iterator res;
	res = m_guilds.find(guild_id);
	if(res == m_guilds.end())
		return(false);
	GuildInfo *info = res->second;

	//escape our strings.
	uint32 len = strlen(motd);
	uint32 len2 = strlen(setter);
	auto esc = new char[len * 2 + 1];
	auto esc_set = new char[len2 * 2 + 1];
	m_db->DoEscapeString(esc, motd, len);
	m_db->DoEscapeString(esc_set, setter, len2);

	//insert the new `guilds` entry
	std::string query = StringFormat("UPDATE guilds SET motd='%s',motd_setter='%s' WHERE id=%d", esc, esc_set, guild_id);
	auto results = m_db->QueryDatabase(query);

	if (!results.Success())
	{
		safe_delete_array(esc);
		safe_delete_array(esc_set);
		return false;
	}
	safe_delete_array(esc);
	safe_delete_array(esc_set);

	Log(Logs::Detail, Logs::Guilds, "Set MOTD for guild %d in the database", guild_id);

	info->motd = motd;	//update our local record.
	info->motd_setter = setter;	//update our local record.

	return true;
}

bool BaseGuildManager::DBSetGuildURL(uint32 GuildID, const char* URL)
{
	if(m_db == nullptr)
		return false;

	auto res = m_guilds.find(GuildID);
	if(res == m_guilds.end())
		return false;

	GuildInfo *info = res->second;

	//escape our strings.
	uint32 len = strlen(URL);
	auto esc = new char[len * 2 + 1];
	m_db->DoEscapeString(esc, URL, len);

    std::string query = StringFormat("UPDATE guilds SET url='%s' WHERE id=%d", esc, GuildID);
	auto results = m_db->QueryDatabase(query);

	if (!results.Success())
	{
		safe_delete_array(esc);
		return(false);
	}
	safe_delete_array(esc);

	Log(Logs::Detail, Logs::Guilds, "Set URL for guild %d in the database", GuildID);

	info->url = URL;	//update our local record.

	return true;
}

bool BaseGuildManager::DBSetGuildChannel(uint32 GuildID, const char* Channel)
{
	if(m_db == nullptr)
		return(false);

	auto res = m_guilds.find(GuildID);

	if(res == m_guilds.end())
		return(false);

	GuildInfo *info = res->second;

	//escape our strings.
	uint32 len = strlen(Channel);
	auto esc = new char[len * 2 + 1];
	m_db->DoEscapeString(esc, Channel, len);

    std::string query = StringFormat("UPDATE guilds SET channel='%s' WHERE id=%d", esc, GuildID);
    auto results = m_db->QueryDatabase(query);

	if (!results.Success())
	{
		safe_delete_array(esc);
		return(false);
	}
	safe_delete_array(esc);

	Log(Logs::Detail, Logs::Guilds, "Set Channel for guild %d in the database", GuildID);

	info->channel = Channel;	//update our local record.

	return(true);
}

bool BaseGuildManager::DBSetGuildRaidEnabled(uint32 GuildID, uint8 RaidEnabled)
{
	if (m_db == nullptr)
		return(false);

	auto res = m_guilds.find(GuildID);

	if (res == m_guilds.end())
		return(false);

	GuildInfo* info = res->second;

	std::string query = StringFormat("UPDATE guilds SET raid_enabled=%d WHERE id=%d", RaidEnabled, GuildID);
	auto results = m_db->QueryDatabase(query);

	if (!results.Success())
	{
		return(false);
	}

	Log(Logs::Detail, Logs::Guilds, "Set Raid Enabled for guild %d in the database", GuildID);

	info->raid_enabled = RaidEnabled;	//update our local record.

	return(true);
}

// Call inside a GuildChangeTransaction. True (refuse) when charid is the canonical leader
// of a guild and this write would move them out of it, or leave them below GUILD_LEADER in it.
// Also true when the check itself fails, so a database error never orphans a guild.
bool BaseGuildManager::IsProtectedGuildLeaderChange(uint32 charid, uint32 guild_id, uint8 rank)
{
	auto led = m_db->QueryDatabase(fmt::format(
		"SELECT id FROM guilds WHERE leader = {} AND id > 1 AND (id <> {} OR {} <> {}) LIMIT 1 FOR UPDATE",
		charid, guild_id, rank, GUILD_LEADER), false);
	if (!led.Success()) {
		LogError("Could not check guild leadership for character [{}]; membership change refused.", charid);
		return true;
	}
	if (led.RowCount() == 0) {
		return false;
	}
	LogInfo("Refused membership change for character [{}]: leads guild [{}]. A GM must transfer leadership first.",
		charid, (*led.begin())[0]);
	return true;
}

bool BaseGuildManager::DBSetGuild(uint32 charid, uint32 guild_id, uint8 rank) {
	if(m_db == nullptr) {
		Log(Logs::Detail, Logs::Guilds, "Requested to set char to guild %d when we have no database object.", guild_id);
		return(false);
	}

	// Every membership write takes the lifecycle lock and refuses to move or demote a
	// canonical guild leader. Only StaffSetGuildLeader / StaffDisbandGuild change ownership.
	GuildChangeTransaction transaction(*m_db);
	if (!transaction) {
		return false;
	}
	if (IsProtectedGuildLeaderChange(charid, guild_id, rank)) {
		return false;
	}

	if (guild_id != GUILD_NONE) {
		const auto membership = m_db->QueryDatabase(fmt::format(
			"REPLACE INTO guild_members (char_id, guild_id, `rank`, public_note) VALUES ({}, {}, {}, '')",
			charid, guild_id, rank), false);
		if (!membership.Success()) {
			return false;
		}

		const auto cancelled = m_db->QueryDatabase(fmt::format(
			"UPDATE guild_creation_requests r CROSS JOIN ("
			"SELECT COUNT(*) AS total, COALESCE(SUM(character_id = {0}), 0) AS cancelled "
			"FROM guild_creation_requests WHERE status = 'pending') pending "
			"SET r.status = 'cancelled', r.reviewed_at = UNIX_TIMESTAMP(), "
			"r.cancelled_joined_guild_id = {1}, r.discord_notice_pending = 0, r.review_notice_pending = 1, "
			"r.discord_review_notice_pending = 1, r.discord_pending_count = pending.total - pending.cancelled, "
			"r.discord_notice_queued_at = CURRENT_TIMESTAMP(6) "
			"WHERE r.character_id = {0} AND r.status = 'pending'", charid, guild_id), false);
		if (!cancelled.Success() || !transaction.Commit()) {
			return false;
		}
	} else {
		const auto results = m_db->QueryDatabase(fmt::format(
			"DELETE FROM guild_members WHERE char_id = {}", charid), false);
		if (!results.Success() || !transaction.Commit()) {
			return false;
		}
	}
	Log(Logs::Detail, Logs::Guilds, "Set char %d to guild %d and rank %d in the database.", charid, guild_id, rank);
	return true;
}

bool BaseGuildManager::DBSetGuildRank(uint32 charid, uint8 rank) {
	if (!m_db) {
		return false;
	}
	GuildChangeTransaction transaction(*m_db);
	if (!transaction) {
		return false;
	}
	// The canonical leader keeps GUILD_LEADER in their own guild. DBSetGuildLeader demotes
	// the old leader only after guilds.leader has moved, so that path still passes.
	auto membership = m_db->QueryDatabase(fmt::format(
		"SELECT guild_id FROM guild_members WHERE char_id = {} FOR UPDATE", charid), false);
	if (!membership.Success()) {
		return false;
	}
	const uint32 guild_id = membership.RowCount() != 0 ?
		Strings::ToUnsignedInt((*membership.begin())[0]) : GUILD_NONE;
	if (guild_id != GUILD_NONE && IsProtectedGuildLeaderChange(charid, guild_id, rank)) {
		return false;
	}
	std::string query = StringFormat("UPDATE guild_members SET `rank`=%d WHERE char_id=%d", rank, charid);
	return QueryWithLogging(query, "setting a guild member's rank") && transaction.Commit();
}

bool BaseGuildManager::DBSetBankerFlag(uint32 charid, bool is_banker) {
	std::string query = StringFormat("UPDATE guild_members SET banker=%d WHERE char_id=%d",
		is_banker? 1: 0, charid);
	return(QueryWithLogging(query, "setting a guild member's banker flag"));
}

bool BaseGuildManager::GetBankerFlag(uint32 CharID)
{
	if(!m_db)
		return false;

    std::string query = StringFormat("select `banker` from `guild_members` where char_id=%i LIMIT 1", CharID);
    auto results = m_db->QueryDatabase(query);
	if(!results.Success())
	{
		return false;
	}

	if(results.RowCount() != 1)
		return false;

	auto row = results.begin();

	bool IsBanker = atoi(row[0]);

	return IsBanker;
}

bool BaseGuildManager::DBSetAltFlag(uint32 charid, bool is_alt)
{
	std::string query = StringFormat("UPDATE guild_members SET alt=%d WHERE char_id=%d",
		is_alt ? 1: 0, charid);

	return(QueryWithLogging(query, "setting a guild member's alt flag"));
}

bool BaseGuildManager::GetAltFlag(uint32 CharID)
{
    if(!m_db)
		return false;

    std::string query = StringFormat("SELECT `alt` FROM `guild_members` WHERE char_id=%i LIMIT 1", CharID);
    auto results = m_db->QueryDatabase(query);
	if(!results.Success())
	{
		return false;
	}

	if(results.RowCount() != 1)
		return false;

	auto row = results.begin();

	bool IsAlt = atoi(row[0]);

	return IsAlt;
}

bool BaseGuildManager::DBSetPublicNote(uint32 charid, const char* note) {
	if(m_db == nullptr)
		return(false);

	//escape our strings.
	uint32 len = strlen(note);
	auto esc = new char[len * 2 + 1];
	m_db->DoEscapeString(esc, note, len);

	//insert the new `guilds` entry
	std::string query = StringFormat("UPDATE guild_members SET public_note='%s' WHERE char_id=%d", esc, charid);
	safe_delete_array(esc);
	auto results = m_db->QueryDatabase(query);

	if (!results.Success())
	{
		return false;
	}

	Log(Logs::Detail, Logs::Guilds, "Set public not for char %d", charid);

	return true;
}

bool BaseGuildManager::QueryWithLogging(std::string query, const char *errmsg) {
	if(m_db == nullptr)
		return(false);

    auto results = m_db->QueryDatabase(query);

	if (!results.Success())
	{
		return(false);
	}

	return(true);
}

//factored out so I dont have to copy this crap.
#define GuildMemberBaseQuery \
"SELECT c.id,c.name,c.class,c.level,c.last_login,c.zone_id," \
" g.guild_id,g.rank," \
" g.banker,g.public_note,g.alt " \
" FROM `character_data` AS c LEFT JOIN guild_members AS g ON c.id=g.char_id "

static void ProcessGuildMember(MySQLRequestRow row, CharGuildInfo &into) {
	//fields from `characer_`
	into.char_id		= atoi(row[0]);
	into.char_name		= row[1];
	into.class_			= atoi(row[2]);
	into.level			= atoi(row[3]);
	into.time_last_on	= atoul(row[4]);
	into.zone_id		= atoi(row[5]);

	//fields from `guild_members`, leave at defaults if missing
	into.guild_id		= row[6] ? atoi(row[6]) : GUILD_NONE;
	into.rank			= row[7] ? atoi(row[7]) : (GUILD_MAX_RANK+1);
	into.banker			= row[8]? (row[8][0] == '0'?false:true) : false;
	into.public_note	= row[9]? row[9] : "";
	into.alt		= row[10]? (row[10][0] == '0'?false:true) : false;

	//a little sanity checking/cleanup
	if(into.guild_id == 0)
		into.guild_id = GUILD_NONE;
	if(into.rank > GUILD_MAX_RANK)
		into.rank = GUILD_RANK_NONE;
}


bool BaseGuildManager::GetEntireGuild(uint32 guild_id, std::vector<CharGuildInfo *> &members) {
	members.clear();

	if(m_db == nullptr)
		return(false);

	//load up the rank info for each guild.
	std::string query = StringFormat(GuildMemberBaseQuery " WHERE g.guild_id=%d", guild_id);
	auto results = m_db->QueryDatabase(query);
	if (!results.Success()) {
		return false;
	}

	for (auto row = results.begin(); row != results.end(); ++row) {
		auto ci = new CharGuildInfo;
		ProcessGuildMember(row, *ci);
		members.push_back(ci);
	}

	Log(Logs::Detail, Logs::Guilds, "Retreived entire guild member list for guild %d from the database", guild_id);

	return true;
}

bool BaseGuildManager::GetCharInfo(const char *char_name, CharGuildInfo &into) {
	if(m_db == nullptr) {
		Log(Logs::Detail, Logs::Guilds, "Requested char info on %s when we have no database object.", char_name);
		return(false);
	}

	//escape our strings.
	uint32 nl = strlen(char_name);
	auto esc = new char[nl * 2 + 1];
	m_db->DoEscapeString(esc, char_name, nl);

	//load up the rank info for each guild.
    std::string query = StringFormat(GuildMemberBaseQuery " WHERE c.name='%s'", esc);
    safe_delete_array(esc);
    auto results = m_db->QueryDatabase(query);
	if (!results.Success()) {
		return false;
	}

	if (results.RowCount() == 0)
        return false;

    auto row = results.begin();
    ProcessGuildMember(row, into);
    Log(Logs::Detail, Logs::Guilds, "Retreived guild member info for char %s from the database", char_name);

	return true;


}

bool BaseGuildManager::GetCharInfo(uint32 char_id, CharGuildInfo &into) {
	if(m_db == nullptr) {
		Log(Logs::Detail, Logs::Guilds, "Requested char info on %d when we have no database object.", char_id);
		return false;
	}

	//load up the rank info for each guild.
	std::string query;
    query = StringFormat(GuildMemberBaseQuery " WHERE c.id=%d", char_id);
    auto results = m_db->QueryDatabase(query);
	if (!results.Success()) {
		return false;
	}

    if (results.RowCount() == 0)
        return false;

    auto row = results.begin();
    ProcessGuildMember(row, into);
    Log(Logs::Detail, Logs::Guilds, "Retreived guild member info for char %d", char_id);

	return true;

}

unsigned char *BaseGuildManager::MakeOldGuildList(uint32 &length) const {

	int32 size = 4;
	GuildsList_Struct* gl = new struct GuildsList_Struct;
	memset(gl,0,sizeof(GuildsList_Struct));

	for (int16 r = 0; r <= RuleI(Guild, MaxGuilds); r++) {
		std::string tmp;
		if(GetGuildNameByID(r,tmp))
		{
			memcpy(gl->Guilds[r].name,tmp.c_str(),64);
			gl->Guilds[r].guildID = r;
			gl->Guilds[r].exists = 1;
			Log(Logs::Detail, Logs::Guilds, "Added Guild: %i (%s)", gl->Guilds[r].guildID, gl->Guilds[r].name);
		}
		else
		{
			gl->Guilds[r].guildID = r;
			gl->Guilds[r].exists = 0;
		}

		gl->Guilds[r].unknown1 = 0xFFFFFFFF;
		gl->Guilds[r].unknown3 = 0xFFFFFFFF;
		size += sizeof(GuildsListEntry_Struct);
	}
	length = size;

	unsigned char *buffer = new uint8[length];
	memcpy(buffer, gl, length);
	safe_delete(gl);

	return(buffer);
}

const char *BaseGuildManager::GetRankName(uint32 guild_id, uint8 rank) const {
	if(rank > GUILD_MAX_RANK)
		return("Invalid Rank");
	std::map<uint32, GuildInfo *>::const_iterator res;
	res = m_guilds.find(guild_id);
	if(res == m_guilds.end())
		return("Invalid Guild Rank");
	return(res->second->ranks[rank].name.c_str());
}

const char *BaseGuildManager::GetGuildName(uint32 guild_id) const {
	if(guild_id == GUILD_NONE)
		return("");
	std::map<uint32, GuildInfo *>::const_iterator res;
	res = m_guilds.find(guild_id);
	if(res == m_guilds.end())
		return("Invalid Guild");
	return(res->second->name.c_str());
}

bool BaseGuildManager::GetGuildNameByID(uint32 guild_id, std::string &into) const {
	std::map<uint32, GuildInfo *>::const_iterator res;
	res = m_guilds.find(guild_id);
	if(res == m_guilds.end())
		return(false);
	into = res->second->name;
	return(true);
}

uint32 BaseGuildManager::GetGuildIDByName(const char *GuildName)
{
	std::map<uint32, GuildInfo *>::iterator Iterator;

	for(Iterator = m_guilds.begin(); Iterator != m_guilds.end(); ++Iterator)
	{
		if(!strcasecmp((*Iterator).second->name.c_str(), GuildName))
			return (*Iterator).first;
	}

	return GUILD_NONE;
}

bool BaseGuildManager::GetGuildMOTD(uint32 guild_id, char* motd_buffer, char* setter_buffer) const {
	std::map<uint32, GuildInfo*>::const_iterator res;
	res = m_guilds.find(guild_id);
	if (res == m_guilds.end())
		return(false);
	strn0cpy(motd_buffer, res->second->motd.c_str(), 512);
	strn0cpy(setter_buffer, res->second->motd_setter.c_str(), 64);
	return(true);
}

bool BaseGuildManager::IsGuildRaidEnabled(uint32 guild_id) 
{
	std::map<uint32, GuildInfo *>::const_iterator res;
	res = m_guilds.find(guild_id);
	if(res == m_guilds.end())
		return 0;

	return res->second->raid_enabled ? true : false;
}

bool BaseGuildManager::GetGuildURL(uint32 GuildID, char *URLBuffer) const
{
	std::map<uint32, GuildInfo *>::const_iterator res;
	res = m_guilds.find(GuildID);
	if(res == m_guilds.end())
		return(false);
	strn0cpy(URLBuffer, res->second->url.c_str(), 512);

	return(true);
}

bool BaseGuildManager::GetGuildChannel(uint32 GuildID, char *ChannelBuffer) const
{
	std::map<uint32, GuildInfo *>::const_iterator res;
	res = m_guilds.find(GuildID);
	if(res == m_guilds.end())
		return(false);
	strn0cpy(ChannelBuffer, res->second->channel.c_str(), 128);
	return(true);
}

bool BaseGuildManager::GuildExists(uint32 guild_id) const {
	if(guild_id == GUILD_NONE)
		return(false);
	return(m_guilds.find(guild_id) != m_guilds.end());
}

bool BaseGuildManager::IsGuildLeader(uint32 guild_id, uint32 char_id) const {
	if(guild_id == GUILD_NONE) {
		Log(Logs::Detail, Logs::Guilds, "Check leader for char %d: not a guild.", char_id);
		return(false);
	}
	std::map<uint32, GuildInfo *>::const_iterator res;
	res = m_guilds.find(guild_id);
	if(res == m_guilds.end()) {
		Log(Logs::Detail, Logs::Guilds, "Check leader for char %d: invalid guild.", char_id);
		return(false);	//invalid guild
	}
	Log(Logs::Detail, Logs::Guilds, "Check leader for guild %d, char %d: leader id=%d", guild_id, char_id, res->second->leader_char_id);
	return(char_id == res->second->leader_char_id);
}

uint32 BaseGuildManager::FindGuildByLeader(uint32 leader) const {
	std::map<uint32, GuildInfo *>::const_iterator cur, end;
	cur = m_guilds.begin();
	end = m_guilds.end();
	for(; cur != end; ++cur) {
		if(cur->second->leader_char_id == leader)
			return(cur->first);
	}
	return(GUILD_NONE);
}

//returns the rank to be sent to the client for display purposes, given their eqemu rank.
uint8 BaseGuildManager::GetDisplayedRank(uint32 guild_id, uint8 rank, uint32 char_id) const {
	std::map<uint32, GuildInfo *>::const_iterator res;
	res = m_guilds.find(guild_id);
	if(res == m_guilds.end())
		return(3);	//invalid guild rank
	if (rank == GUILD_LEADER || res->second->ranks[rank].permissions[GUILD_WARPEACE] || res->second->leader_char_id == char_id)
		return(2);	//leader rank
	else if (res->second->ranks[rank].permissions[GUILD_INVITE] || res->second->ranks[rank].permissions[GUILD_REMOVE] || res->second->ranks[rank].permissions[GUILD_MOTD])
		return(1);	//officer rank
	return(0);	//member rank
}

bool BaseGuildManager::CheckGMStatus(uint32 guild_id, uint8 status) const {
	if(status >= 250) {
		Log(Logs::Detail, Logs::Guilds, "Check permission on guild %d with user status %d > 250, granted.", guild_id, status);
		return(true);	//250+ as allowed anything
	}

	std::map<uint32, GuildInfo *>::const_iterator res;
	res = m_guilds.find(guild_id);
	if(res == m_guilds.end()) {
		Log(Logs::Detail, Logs::Guilds, "Check permission on guild %d with user status %d, no such guild, denied.", guild_id, status);
		return(false);	//invalid guild
	}

	bool granted = (res->second->minstatus <= status);

	Log(Logs::Detail, Logs::Guilds, "Check permission on guild %s (%d) with user status %d. Min status %d: %s",
		res->second->name.c_str(), guild_id, status, res->second->minstatus, granted?"granted":"denied");

	return(granted);
}

bool BaseGuildManager::CheckPermission(uint32 guild_id, uint8 rank, GuildAction act) const {
	if(rank > GUILD_MAX_RANK) {
		Log(Logs::Detail, Logs::Guilds, "Check permission on guild %d and rank %d for action %s (%d): Invalid rank, denied.",
			guild_id, rank, GuildActionNames[act], act);
		return(false);	//invalid rank
	}
	std::map<uint32, GuildInfo *>::const_iterator res;
	res = m_guilds.find(guild_id);
	if(res == m_guilds.end()) {
		Log(Logs::Detail, Logs::Guilds, "Check permission on guild %d and rank %d for action %s (%d): Invalid guild, denied.",
			guild_id, rank, GuildActionNames[act], act);
		return(false);	//invalid guild
	}

	bool granted = res->second->ranks[rank].permissions[act];

	Log(Logs::Detail, Logs::Guilds, "Check permission on guild %s (%d) and rank %s (%d) for action %s (%d): %s",
		res->second->name.c_str(), guild_id,
		res->second->ranks[rank].name.c_str(), rank,
		GuildActionNames[act], act,
		granted?"granted":"denied");

	return(granted);
}

bool BaseGuildManager::LocalDeleteGuild(uint32 guild_id) {
	std::map<uint32, GuildInfo *>::iterator res;
	res = m_guilds.find(guild_id);
	if(res == m_guilds.end())
		return(false);	//invalid guild
	m_guilds.erase(res);
	return(true);
}

void BaseGuildManager::ClearGuilds() {
	std::map<uint32, GuildInfo *>::iterator cur, end;
	cur = m_guilds.begin();
	end = m_guilds.end();
	for(; cur != end; ++cur) {
		delete cur->second;
	}
	m_guilds.clear();
}

BaseGuildManager::RankInfo::RankInfo() {
	uint8 r;
	for(r = 0; r < _MaxGuildAction; r++)
		permissions[r] = false;
}

BaseGuildManager::GuildInfo::GuildInfo() {
	leader_char_id = 0;
	raid_enabled = 0;
	minstatus = 0;
}

uint32 BaseGuildManager::DoesAccountContainAGuildLeader(uint32 AccountID)
{
	std::string query = StringFormat("SELECT guild_id FROM guild_members WHERE char_id IN "
		"(SELECT id FROM `character_data` WHERE account_id = %i) AND rank = 2",
                                    AccountID);
    auto results = m_db->QueryDatabase(query);
	if (!results.Success())
	{
		return 0;
	}

	return results.RowCount();
}

std::string BaseGuildManager::GetGuildNameByID(uint32 guild_id) const {
	if (guild_id == GUILD_NONE) {
		return std::string();
	}

	std::map<uint32, GuildInfo*>::const_iterator res;
	res = m_guilds.find(guild_id);
	if (res == m_guilds.end()) {
		return "Invalid Guild";
	}

	return res->second->name;
}

std::string BaseGuildManager::GetGuildRankName(uint32 guild_id, uint8 rank) const
{
	if (rank > GUILD_MAX_RANK) {
		return "Invalid Rank";
	}

	std::map<uint32, GuildInfo*>::const_iterator res;
	res = m_guilds.find(guild_id);
	if (res == m_guilds.end()) {
		return "Invalid Guild Rank";
	}

	return res->second->ranks[rank].name;
}

uint32 BaseGuildManager::GetGuildIDByCharacterID(uint32 character_id)
{
	if (!m_db) {
		return GUILD_NONE;
	}

	std::string query = fmt::format(
		"SELECT `guild_id` FROM `guild_members` WHERE char_id = {} LIMIT 1",
		character_id
	);
	auto results = m_db->QueryDatabase(query);
	if (!results.Success() || !results.RowCount()) {
		return GUILD_NONE;
	}

	auto row = results.begin();
	auto guild_id = std::stoul(row[0]);
	return guild_id;
}

bool BaseGuildManager::IsCharacterInGuild(uint32 character_id, uint32 guild_id)
{
	auto current_guild_id = GetGuildIDByCharacterID(character_id);

	if (current_guild_id == GUILD_NONE) {
		return false;
	}

	if (guild_id && current_guild_id != guild_id) {
		return false;
	}

	return true;
}
