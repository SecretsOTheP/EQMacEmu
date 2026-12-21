#ifndef GUILD_BASE_H_
#define GUILD_BASE_H_
#include <set>

#include "guilds.h"
#include <map>
#include <optional>
#include <string>
#include <vector>

class Database;

class CharGuildInfo {
public:
	//fields from `characer_`
	uint32	char_id;
	std::string	char_name;
	uint8	class_;
	uint16	level;
	uint32	time_last_on;
	uint32	zone_id;

	//fields from `guild_members`
	uint32	guild_id;
	uint8	rank;
	bool	banker;
	bool	alt;
	std::string	public_note;
};

//this object holds guild functionality shared between world and zone.
class BaseGuildManager {
public:
	BaseGuildManager();
	virtual ~BaseGuildManager();

	//this must be called before doing anything else with this object
	void SetDatabase(Database *db) { m_db = db; }

	bool LoadGuilds();
	bool RefreshGuild(uint32 guild_id);

	//guild edit actions.
	uint32	CreateGuild(const char* name, uint32 leader_char_id);
	bool	ChangePlayerGuild(uint32 character_id, uint32 account_id, uint32 ip,
	                         const std::string& name, uint32 disband_id, std::string& message,
	                         uint32 request_id = 0, uint32 reviewer_character_id = 0, uint32 reviewer_account_id = 0);
	static constexpr int GuildCreationMinLevel = 25;
	std::string GuildCreationEligibility(uint32 account_id) const;
	static constexpr int GuildRequestReviewWindow = 7 * 24 * 60 * 60;
	bool	ExpirePendingGuildRequests();
	bool	ReservePendingGuildCreationIds();
	bool	ReviewPlayerGuildCreation(uint32 request_id, uint32 guild_id, uint32 reviewer_character_id,
	                                 uint32 reviewer_account_id, bool approve, std::string& message);
	bool	ReviewPlayerGuildDisband(uint32 request_id, uint32 reviewer_character_id,
	                                uint32 reviewer_account_id, bool approve, std::string& message);
	// Staff-only lifecycle actions for petitions and orphaned guilds. Both run under the
	// guild lifecycle lock, are logged to guild_staff_actions and posted to staff Discord.
	bool	StaffSetGuildLeader(uint32 guild_id, uint32 leader_char_id, uint32 reviewer_character_id,
	                            uint32 reviewer_account_id, const std::string& reason, std::string& message);
	bool	StaffDisbandGuild(uint32 guild_id, uint32 reviewer_character_id, uint32 reviewer_account_id,
	                          const std::string& reason, std::string& message);
	// World calls this on a timer: refreshes guilds.leader_account_id and records guilds
	// whose leader character is missing or deleted in guild_orphan_warnings.
	bool	CheckGuildLeaders();
	// Guild abandonment is GM opt-in. World checks the canonical leader's clock hourly.
	bool StaffSetGuildAbandonment(uint32 guild_id, uint32 reviewer_character_id, uint32 reviewer_account_id,
		const std::string& mode, std::string& message);
	bool CheckGuildCapacity();
	struct GuildAbandonmentBroadcast {
		uint32 guild_id = 0;
		std::string message;
	};
	bool	CheckGuildAbandonment(std::vector<GuildAbandonmentBroadcast>& broadcasts);
	// Daily (6 AM server time): small-guild activity gate for private instances and the shell-guild staff flag.
	bool	CheckGuildActivity(std::vector<GuildAbandonmentBroadcast>& broadcasts, std::string* skip_reason = nullptr);
	// Purges leftover per-ID instance state for IDs that no longer belong to a guild and
	// have no running zone, so the ID returns to the Guild:MaxGuilds pool.
	bool	SweepDeletedGuildState(const std::set<uint32>& running_guild_ids);
	// Text shown to a member on zone-in while their guild is in the abandonment window.
	std::string GetGuildAbandonmentNotice(uint32 guild_id);
	bool	RenameGuild(uint32 guild_id, const char* name);
	bool	SetGuildMOTD(uint32 guild_id, const char* motd, const char *setter);

	bool SetGuildRaidEnabled(uint32 guild_id, uint8 raid_enabled);

	//character edit actions
	bool	SetGuildLeader(uint32 guild_id, uint32 leader_char_id);
	bool	SetGuild(uint32 charid, uint32 guild_id, uint8 rank);
	bool	SetGuildRank(uint32 charid, uint8 rank);
	bool	SetBankerFlag(uint32 charid, bool is_banker);
	bool	ForceRankUpdate(uint32 charid);
	bool	GetAltFlag(uint32 CharID);
	bool	SetAltFlag(uint32 charid, bool is_alt);
	bool	GetBankerFlag(uint32 CharID);
	bool	SetPublicNote(uint32 charid, const char *note);

	//queries
	bool	GetCharInfo(const char *char_name, CharGuildInfo &into);
	bool	GetCharInfo(uint32 char_id, CharGuildInfo &into);
	bool	GetEntireGuild(uint32 guild_id, std::vector<CharGuildInfo *> &members);	//caller is responsible for deleting each pointer in the resulting vector.
	bool	GuildExists(uint32 guild_id) const;
	bool	GetGuildMOTD(uint32 guild_id, char *motd_buffer, char *setter_buffer) const;
	bool	GetGuildURL(uint32 GuildID, char *URLBuffer) const;
	bool	GetGuildChannel(uint32 GuildID, char *ChannelBuffer) const;
	const char *GetRankName(uint32 guild_id, uint8 rank) const;
	const char *GetGuildName(uint32 guild_id) const;
	std::string GetGuildNameByID(uint32 guild_id) const;
	std::string GetGuildRankName(uint32 guild_id, uint8 rank) const;
	bool IsCharacterInGuild(uint32 character_id, uint32 guild_id = 0);
	bool	GetGuildNameByID(uint32 guild_id, std::string &into) const;
	uint32	GetGuildIDByName(const char *GuildName);
	bool	IsGuildRaidEnabled(uint32 guild_id);
	uint32 GetGuildIDByCharacterID(uint32 character_id);
	bool	IsGuildLeader(uint32 guild_id, uint32 char_id) const;
	uint8	GetDisplayedRank(uint32 guild_id, uint8 rank, uint32 char_id) const;
	bool	CheckGMStatus(uint32 guild_id, uint8 status) const;
	bool	CheckPermission(uint32 guild_id, uint8 rank, GuildAction act) const;
//	uint32	Getguild_id(uint32 eqid);
	uint32	FindGuildByLeader(uint32 leader) const;
//	void	GetGuildMembers(uint32 guild_id,GuildMember_Struct* gms);
	uint32	NumberInGuild(uint32 guild_id);
//	bool	GetGuildRanks(uint32 guildeqid, GuildRanks_Struct* gr);
//	bool	EditGuild(uint32 guild_id, uint8 ranknum, GuildRankLevel_Struct* grl);

	unsigned char *MakeOldGuildList(uint32 &length) const;	//make a guild list packet, returns ownership of the buffer.

	static const char *const GuildActionNames[_MaxGuildAction];
	uint32	DoesAccountContainAGuildLeader(uint32 AccountID);

protected:
	//the methods which must be defined by base classes.
	virtual void SendGuildRefresh(uint32 guild_id, bool name, bool motd, bool rank, bool relation) = 0;
	virtual void SendCharRefresh(uint32 old_guild_id, uint32 guild_id, uint32 charid) = 0;
	virtual void SendRankUpdate(uint32 CharID) = 0;
	virtual void SendGuildDelete(uint32 guild_id) = 0;

	uint32	DBCreateGuild(const char* name, uint32 leader_char_id, uint32 guild_id);
	bool	DBDeleteGuild(uint32 guild_id);
	bool	DBRenameGuild(uint32 guild_id, const char* name);
	bool	DBSetGuildLeader(uint32 guild_id, uint32 leader_char_id);
	bool	DBSetGuildMOTD(uint32 guild_id, const char* motd, const char *setter);
	bool	DBSetGuildURL(uint32 GuildID, const char* URL);
	bool	DBSetGuildChannel(uint32 GuildID, const char* Channel);
	bool	DBSetGuildRaidEnabled(uint32 GuildID, uint8 RaidEnabled);
	bool	DBSetGuild(uint32 charid, uint32 guild_id, uint8 rank);
	bool	IsProtectedGuildLeaderChange(uint32 charid, uint32 guild_id, uint8 rank);
	bool	DBSetGuildRank(uint32 charid, uint8 rank);
	bool	DBSetBankerFlag(uint32 charid, bool is_banker);
	bool	DBSetAltFlag(uint32 charid, bool is_alt);
	bool	DBSetPublicNote(uint32 charid, const char *note);
	bool	QueryWithLogging(std::string query, const char *errmsg);
//	void	DBSetPublicNote(uint32 guild_id,char* charname, char* note);

	bool	LocalDeleteGuild(uint32 guild_id);

	class RankInfo {
	public:
		RankInfo();
		std::string name;
		bool permissions[_MaxGuildAction];
	};
	class GuildInfo {
	public:
		GuildInfo();
		std::string name;
		std::string motd;
		std::string motd_setter;
		std::string url;
		std::string channel;
		uint8 raid_enabled;

		uint32 leader_char_id;
		uint8 minstatus;
		RankInfo ranks[GUILD_MAX_RANK+1];
	};

	std::map<uint32, GuildInfo *> m_guilds;	//we own the pointers in this map
	void ClearGuilds();	//clears internal structure

	Database *m_db;	//we do not own this

	bool _StoreGuildDB(uint32 guild_id);
	GuildInfo *_CreateGuild(uint32 guild_id, const char *guild_name, uint32 account_id, uint8 minstatus, const char *guild_motd, const char *motd_setter, const char *Channel, const char *URL, uint8 raid_enabled);
	std::optional<uint32> _GetFreeGuildID(uint32 preferred_id = GUILD_NONE, uint32 ignored_request_id = 0,
		uint32* available_slots = nullptr);
};


#endif /*GUILD_BASE_H_*/


