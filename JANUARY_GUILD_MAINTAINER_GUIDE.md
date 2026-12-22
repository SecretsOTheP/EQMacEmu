# Project Quarm January — maintainer quick reference

Audience: maintainers and reviewers working on Project Quarm. The server owner decides policy. Values below describe the guild change set; review them against the current branch.

## Start here

- Server rules and guild lifecycle: `common/guild_base.cpp`; public interfaces: `common/guild_base.h`.
- GM guild commands and help: `zone/gm_commands/guild.cpp`; player creation and review commands: `zone/gm_commands/guild_self_service.cpp`.
- Admission and raid checks: `zone/raids.h`, `zone/raids.cpp`, `zone/zoning.cpp`, `zone/doors.cpp`, `zone/client_packet.cpp`.
- Daily schedule: `world/guild_activity_schedule.h` and the activity block in `world/main.cpp`.
- Staff notification formatting and delivery queue: `common/discord/discord_manager.cpp`. UCS calls the existing Discord queue.
- SQL migrations: `utils/sql/git/required/`. Quests are maintained in the adjacent Quests repository.

## Policy values and exactly where to edit

| Policy | Current value | Source and related text |
|---|---|---|
| Guild creation minimum | 25 | `Quarm:GuildCreationMinLevel` in `rule_values`; eligibility and in-game text use the same rule. Change the saved rule and run `#reload rules` to update it. |
| Creation/disband cooldown | 7 days | `Quarm:GuildSelfServiceCooldownDays`. |
| Rejected request cooldown | 24 hours | `Quarm:GuildCreationRejectionCooldownHours`. |
| Request review window | 7 days | `Quarm:GuildRequestReviewWindowDays`; also governs disband request expiry. |
| Guild ID cap | `Guild:MaxGuilds = 300` in January | Existing DB rule; allocator `BaseGuildManager::_GetFreeGuildID`. Ordinary IDs are 2–299. ID 1 is reserved. No hardcoded cap change needed. |
| Capacity alert | 25 or fewer real available IDs; report changed count only | `GuildSlotWarningThreshold`, `QueueGuildSlotWarning`, `CheckGuildCapacity` in guild_base.cpp; `SendGuildSlotWarnings` in discord_manager.cpp. |
| Abandonment | Off by default; GM opt-in for a specific guild | `guilds.abandonment_started_at` default 0; `StaffSetGuildAbandonment`, `CheckGuildAbandonment`, `GetGuildAbandonmentNotice`. |
| Armed timer | 120 days; delete on day 121 | `Quarm:GuildAbandonmentDays`; warnings shift relative to the configured duration. Staff alerts at the first and final-week stages. |
| Slot reuse | 1 hour | `GuildIdReuseDelay`; allocator and cleanup. |
| Raid leader unlock | 46 | `Quarm:GuildInstanceLeaderMinLevel`; guilds already raid-enabled at release are grandfathered. Future guilds require a qualifying canonical leader. |
| Admission player level | 46 | `Quarm:GuildInstancePlayerMinLevel`; normal private-instance entry and engage checks. |
| Activity threshold | 6 distinct forum accounts | `Quarm:GuildActivityMinAccounts`; messages and report use the same rule. |
| Activity level | 46 | `Quarm:GuildActivityMinLevel`; separate from admission and unlock levels. |
| Time played | 120 minutes | `Quarm:GuildActivityMinMinutes`; snapshot `character_data.time_played` measured in minutes. |
| Activity window | 7 days | `Quarm:GuildActivityWindowDays`; snapshots, event-query range, retention and continuity. |
| Qualifying gameplay | Event IDs 3,4,12,14,22,30,33,45,46 | `GuildActivityEventTypes`; keep required log list/count in sync and include zoning ID 2 as heartbeat only. IDs map to `common/events/player_events.h`. |
| Two sittings | At least 20 hours between first and last qualifying gameplay event | `Quarm:GuildActivityEventMinSpreadHours`. |
| Staff shell audit | 30 days, at least 3 kills, under 90% host members | `Quarm:GuildShellWindowDays`, `Quarm:GuildShellMinKills`, `Quarm:GuildShellMinMemberPercent`. Staff flag only. Audit classification is `raid_target` only. |
| Daily check | 6 AM Central with DST; hourly retry on failure | `GuildActivitySchedule::ToCentral`, `ShouldAttempt`, `MarkSuccessful` and world activity block. |
| Activity launch | Off until staff enables | `Quarm:EnableGuildActivityGate` defaults off; the one-time activity migration initializes all existing rulesets off. Daily calculations continue. |
| Weekly activity report | Monday 6 AM Central (catch up after a missed check) | `GuildActivitySchedule::ReportWeekStart`, world queues one report per Central week; UCS sends the report. |
| Raid instance mode | Restore/Slow Down; Timekeeper cooldown absent | `Quarm:EnableGuildInstanceRespawnControl`, `Quarm:InstanceMinimumSpawnTime`, `guild_instance_respawns:{id}`; Quests `potranquility/Timekeeper_of_Druzzil_Ro.lua`; zone spawn/admission helpers. |
| Time trial dial minimum | 7 | Quests `potimea/player.lua`; legacy book and outsider gates retain their existing raid-rule thresholds. |
| PoAir rainbow | 600 s recluse cooldown; 3600 s raid/group key authorization | Quests `poair/player.lua`, `RAINBOW_RECLUSE_COOLDOWN_SECONDS`, `RAINBOW_AUTHORIZATION_SECONDS`. |

## How the important paths fit together

**Guild creation:** requests reserve an ID before staff approval. Review commands operate on request ID and guild ID; `pending_guild_id` is unique. Forum links, not raw character count, enforce the account policy. The allocator also excludes pending reservations, recently disbanded IDs, forced guild assignments and residual instance state.

**Abandonment:** `#guild abandonment <guild ID> on|off|status` is GM administrator-only, including a database permission check. On starts the clock now; repeated on does not reset it. Effective clock is the later of activation and the canonical leader's last login (or orphan first-seen). Off clears warnings. The deletion path rechecks under the lifecycle lock. Existing and newly created guilds default off, Guild 1 and server-assigned guilds are protected. The inactivity timer defaults to off and starts when enabled by staff.

**Activity:** a single qualifying character on each of six distinct forum accounts must satisfy level and seven-day playtime. XP/AA/level progress alone qualifies; otherwise gameplay must satisfy the approved spread. Existing event logs are read using `event_created_at (event_type_id,created_at)`. Zoning provides continuity only. The required-log guard and heartbeat return before changing eligibility if data is insufficient. World queues one staff alert per outage and UCS delivers it; success clears the outage latch. Status lives in `guild_activity_status`; daily baseline lives in `character_activity_daily`. There are no new per-combat/chat/zone action writes.

**Instance and loot:** access is checked through the normal book/door, zone, login and engage paths. In normal private instances a loot-locked character can help and cannot receive the relevant loot/coin. Plane of Time uses saved timelines; a helper keeps their original timeline and is ineligible for loot in an outside active copy. Mode and lockout behavior live in zone code and Quests. See the broader developer notes if adjusting those systems.

## GM emergency feature switches

Each requires GM administrator status 100 or higher, supports only `on` or `off`, writes the saved rule in every configured ruleset and uses the existing world/global rule reload.

| Command | Purpose | Rule |
|---|---|---|
| `#lootlock on\|off` | Suspend or restore raid NPC and Plane of Time helper loot/coin lockout enforcement. Ordinary loot permissions, item lockouts and timeline bindings still apply. Lockouts continue to be recorded so enforcement can resume. | `Quarm:EnableRaidLootLockoutEnforcement` |
| `#guild activity on\|off` | Suspend or restore the minimum guild activity restriction on private instance entry/engagement and the in-zone grace check. The daily calculation continues so the gate can resume using current eligibility. | `Quarm:EnableGuildActivityGate` |
| `#guild auto on\|off` | Suspend or restore automatic warnings and disbands for GM-armed guild inactivity timers. Existing timer timestamps are retained; an expired armed timer can disband when auto is restored. | `Quarm:EnableGuildAutomaticAbandonment` |

Activity enforcement defaults off; loot lockouts and global automatic-abandonment enforcement default on. Existing guild abandonment remains opt-in per guild. `#guild abandonment <id> off` cancels an individual timer.

## Common edit recipes

1. **Change inactivity to N days:** set `Quarm:GuildAbandonmentDays`. Delete day and relative warning stages follow the rule. Shortening the duration may make previously armed guilds immediately eligible for deletion; review those guilds before changing it. Run `#reload rules` after editing the database to apply the new timer. A longer saved duration also prevents a stale world rule from deleting the guild.
2. **Change guild activity thresholds:** edit the active database ruleset, then run `#reload rules`. Eligibility updates at the next successful daily check. Before increasing the activity window, ensure event retention and baseline history cover it; keep the gate off while the new history builds.
3. **Change the activity event list:** update qualifying IDs, required settings list and its count as a unit. Zoning ID 2 stays required solely for continuity unless the heartbeat policy is changed. Existing event logging and retention settings are external.
4. **Change capacity warning threshold:** edit `GuildSlotWarningThreshold`. The allocator already calculates real availability, so avoid replacing it with a count of guild rows or the highest guild ID.
5. **Change a message only:** change the formatter at its source. Check both live player message and login warning if the same policy appears in both. No migration is needed for wording.
6. **Change a runtime rule:** use its existing rule name and rule_values/ruleset mechanism when available. Avoid introducing an additional constant with the same purpose.

Useful source-only searches from Server root:

```sh
git grep -n -E 'GuildActivity(Min|Window|Event|RequiredLog)|GuildShell|GuildAbandonment|GuildSlotWarning'
git grep -n -E 'GuildInstance(Player|Leader)MinLevel|CanEnterGuildInstance|CanUseGuildInstanceOnLogin'
git grep -n -E 'guild_activity_skip|guild_activity_report|guild_capacity_last_reported|abandonment_started_at'
git diff --check
```

## Review without starting a realm

For a routine requested adjustment, read the governing function, make the small change in place, verify all dependent references and messages with source search, and inspect the diff. A compile or existing CI can give additional assurance when available. Maintainers do not need to set up a local database, run a realm, log into a client, replay the full QA checklist, or redeploy simply to review or make a routine policy change. Document what was verified and let the owner decide whether behavior-changing changes warrant an additional smoke check. Do not describe source-only review as runtime verification.

Keep lifecycle transactions/locks and the deletion/evacuation path intact for parameter edits. If changing database schema, guild-ID accounting, timeline/loot semantics, or transaction behavior, identify the consequence in the PR description so review can focus on that logic.

## Required migrations

Apply the required migrations in filename order. The base guild creation request table precedes the Discord migration; leader protection precedes abandonment. Apply the grandfathering and cleanup index migrations before activating the new binaries. Activity requires `2026_12_18_Guild_Activity_Gate.sql`; abandonment opt-in requires `2026_12_19_Guild_Abandonment_Opt_In.sql`. `2026_12_21_Guild_Policy_Rules.sql` seeds the editable rules without overriding existing values. Apply the activity migration before deploying its binaries; enforcement remains off until staff explicitly runs `#guild activity on`. Wait for a successful weekly report and review projected eligibility before enabling the gate, ideally outside raid prime time. Until the first successful check, guilds without eligibility rows would be sealed if enforcement were enabled.

## Plane of Time exceptions

The existing AutomatedRaidRotationRaidGuildMemberCountRequirement, AutomatedRaidRotationRaidNonMemberCountRequirement and AutomatedRaidRotationRaidGuildLevelRequirement rules remain on the legacy Plane of Time path. Other private planes use the new two-player eligibility checks. The activity gate is also enforced for private Time; legacy Time raid-size, officer and level rules remain. The activity entry denial text and report use the current database rules. The Time helper marker uses an eight-day quest-global; it must continue to outlast the applicable foreign save for its loot restriction to be effective.

The guild grandfathering migration is one-time and preserves existing raid-enabled guilds, including those with low-level or missing leaders. Newly created guild rows, including reused IDs, default to the normal leader-level requirement. The retired-ID sweep probes only guild IDs with documented prior deletion. The cleanup indexes also cover allocator lookups. Staff must configure the `guild_creation_request` Discord webhook URL before alerts can be delivered.
