#pragma once

#include "database.h"

// Serialize changes to guild ownership and operations that can remove its leader.
class GuildLifecycleLock {
public:
	explicit GuildLifecycleLock(Database& database) : database(database)
	{
		auto result = database.QueryDatabase(
			std::string("SELECT GET_LOCK(CONCAT(DATABASE(), ':guild_lifecycle'), 1)"), false);
		locked = result.Success() && result.RowCount() == 1 && (*result.begin())[0] &&
			(*result.begin())[0][0] == '1';
	}

	GuildLifecycleLock(const GuildLifecycleLock&) = delete;
	GuildLifecycleLock& operator=(const GuildLifecycleLock&) = delete;

	~GuildLifecycleLock()
	{
		if (locked) {
			database.QueryDatabase(std::string("DO RELEASE_LOCK(CONCAT(DATABASE(), ':guild_lifecycle'))"), false);
		}
	}

	explicit operator bool() const { return locked; }

private:
	Database& database;
	bool locked = false;
};
