-- Restore worn haste on items that lost it in the 7/7/2026 patch, and make Typhoon worn haste only.
--
-- Background:
--   The 7/7/2026 patch removed haste (998) from proceffect, but did not set worneffect to 998.
--   Typhoon kept 998 in proceffect but its worntype was set to 0, turning it into a combat proc.
--   Silver Steel Cloak was already corrected by the patch; it is included for completeness.
--
-- Result:
--   | id    | Item                            | Level | Haste | Change                          |
--   |-------|---------------------------------|-------|-------|---------------------------------|
--   | 26765 | Silver Steel Cloak              |    40 |   41% | none (already correct)          |
--   | 11676 | Renard's Belt of Quickness      |    40 |   41% | worneffect 0 -> 998             |
--   | 11684 | Honeycomb Belt                  |    25 |   26% | worneffect 0 -> 998             |
--   | 24006 | Thexian Loop                    |    20 |   21% | worneffect 0 -> 998             |
--   | 32446 | Recherche` Belt of Curwin       |    50 |   51% | worneffect 0 -> 998             |
--   | 22820 | Typhoon, Sword of the Tidalwave |    35 |   36% | proc -> worn, proc fields clear |
--
-- Safe to rerun.

-- Silver Steel Cloak
UPDATE `items`
SET `worneffect` = 998, `worntype` = 2, `wornlevel` = 40, `wornlevel2` = 40,
    `proceffect` = 0, `proctype` = 0, `proclevel` = 0, `proclevel2` = 0, `procrate` = 0
WHERE `id` = 26765;

-- Renard's Belt of Quickness
UPDATE `items`
SET `worneffect` = 998, `worntype` = 2, `wornlevel` = 40, `wornlevel2` = 40,
    `proceffect` = 0, `proctype` = 0, `proclevel` = 0, `proclevel2` = 0, `procrate` = 0
WHERE `id` = 11676;

-- Honeycomb Belt
UPDATE `items`
SET `worneffect` = 998, `worntype` = 2, `wornlevel` = 25, `wornlevel2` = 25,
    `proceffect` = 0, `proctype` = 0, `proclevel` = 0, `proclevel2` = 0, `procrate` = 0
WHERE `id` = 11684;

-- Thexian Loop
UPDATE `items`
SET `worneffect` = 998, `worntype` = 2, `wornlevel` = 20, `wornlevel2` = 20,
    `proceffect` = 0, `proctype` = 0, `proclevel` = 0, `proclevel2` = 0, `procrate` = 0
WHERE `id` = 24006;

-- Recherche` Belt of Curwin
UPDATE `items`
SET `worneffect` = 998, `worntype` = 2, `wornlevel` = 50, `wornlevel2` = 50,
    `proceffect` = 0, `proctype` = 0, `proclevel` = 0, `proclevel2` = 0, `procrate` = 0
WHERE `id` = 32446;

-- Typhoon, Sword of the Tidalwave
UPDATE `items`
SET `worneffect` = 998, `worntype` = 2, `wornlevel` = 35, `wornlevel2` = 35,
    `proceffect` = 0, `proctype` = 0, `proclevel` = 0, `proclevel2` = 0, `procrate` = 0
WHERE `id` = 22820;
