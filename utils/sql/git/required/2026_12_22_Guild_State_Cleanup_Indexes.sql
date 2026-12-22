-- Guild-ID range/equality lookups used by retired-instance cleanup and ID allocation.
CREATE INDEX IF NOT EXISTS guild_cleanup_zone_guild_id ON character_corpses (zone_guild_id);
CREATE INDEX IF NOT EXISTS guild_cleanup_zone_guild_id ON character_corpses_backup (zone_guild_id);
CREATE INDEX IF NOT EXISTS guild_cleanup_zone_guild_id ON character_data (e_zone_guild_id);
CREATE INDEX IF NOT EXISTS guild_cleanup_guild_id ON respawn_times (guild_id);
CREATE INDEX IF NOT EXISTS guild_cleanup_instance_id ON spawn_condition_values (instance_id);
CREATE INDEX IF NOT EXISTS guild_cleanup_force_guild_id ON account (force_guild_id);
