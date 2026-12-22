-- Guild policies can be edited in the database and reloaded without recompiling.
-- Insert defaults for existing rulesets without overwriting a staff choice.
INSERT IGNORE INTO rule_values (ruleset_id, rule_name, rule_value, notes)
SELECT r.ruleset_id, p.rule_name, p.rule_value, p.notes
FROM rule_sets r CROSS JOIN (
SELECT 'Quarm:GuildCreationMinLevel' AS rule_name, '25' AS rule_value, 'Minimum level of a character on a linked forum account for guild creation.' AS notes
UNION ALL SELECT 'Quarm:GuildSelfServiceCooldownDays', '7', 'Guild creation/disband cooldown for game account, forum account and IP.'
UNION ALL SELECT 'Quarm:GuildCreationRejectionCooldownHours', '24', 'Cooldown after guild creation rejection.'
UNION ALL SELECT 'Quarm:GuildRequestReviewWindowDays', '7', 'Days a guild creation or disband request remains pending.'
UNION ALL SELECT 'Quarm:GuildInstanceLeaderMinLevel', '46', 'Highest level required of the canonical guild leader for normal private instance access.'
UNION ALL SELECT 'Quarm:GuildInstancePlayerMinLevel', '46', 'Minimum player level for normal private instance access.'
UNION ALL SELECT 'Quarm:GuildActivityMinAccounts', '6', 'Minimum distinct qualifying forum accounts for private guild instances.'
UNION ALL SELECT 'Quarm:GuildActivityMinLevel', '46', 'Minimum character level for guild activity.'
UNION ALL SELECT 'Quarm:GuildActivityMinMinutes', '120', 'Minimum minutes played during the guild activity window.'
UNION ALL SELECT 'Quarm:GuildActivityWindowDays', '7', 'Number of days of guild activity history.'
UNION ALL SELECT 'Quarm:GuildActivityEventMinSpreadHours', '20', 'Minimum hours between qualifying gameplay events.'
UNION ALL SELECT 'Quarm:GuildShellWindowDays', '30', 'Days of guild raid boss participation history used for staff shell flags.'
UNION ALL SELECT 'Quarm:GuildShellMinKills', '3', 'Minimum raid boss kills before staff shell flags are evaluated.'
UNION ALL SELECT 'Quarm:GuildShellMinMemberPercent', '90', 'Minimum percentage of host guild participants for staff shell flags.'
UNION ALL SELECT 'Quarm:GuildAbandonmentDays', '120', 'Days of inactivity for individually armed guilds; deletion is on the following day.'
) p;

-- A configurable inactivity period can exceed the original 8-bit warning stage.
ALTER TABLE guild_abandonment_notices MODIFY COLUMN stage INT UNSIGNED NOT NULL;
