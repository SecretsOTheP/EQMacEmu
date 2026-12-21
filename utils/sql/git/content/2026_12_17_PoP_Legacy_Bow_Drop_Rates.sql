-- Project Quarm: increase the legacy elemental bow bonus-roll probabilities.
-- Avatar of Smoke and Krziik the Mighty each roll one guaranteed bow when
-- their dedicated optional loot table is selected.
UPDATE loottable_entries
SET probability = 30
WHERE (loottable_id = 87587 AND lootdrop_id = 6150537)
   OR (loottable_id = 6222 AND lootdrop_id = 6150538);
