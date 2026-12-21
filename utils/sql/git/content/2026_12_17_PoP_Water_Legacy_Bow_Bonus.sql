-- Project Quarm: Water equivalent of the existing Air catch-up bow roll.
-- An independent 2% bonus approximates the Air bow's 25% / 12-item roll.
-- Krziik retains the separate 30% legacy bow roll.
INSERT INTO lootdrop (name)
SELECT 'PQ Water Legacy Bow Bonus'
WHERE NOT EXISTS (SELECT 1 FROM lootdrop WHERE name = 'PQ Water Legacy Bow Bonus');

SET @water_bow_drop = (SELECT MIN(id) FROM lootdrop WHERE name = 'PQ Water Legacy Bow Bonus');

INSERT INTO lootdrop_entries (lootdrop_id, item_id, item_charges, equip_item, chance)
VALUES (@water_bow_drop, 27646, 1, 0, 100)
ON DUPLICATE KEY UPDATE chance = VALUES(chance);

-- Water standalone minibosses, Coirnav's three named minis, Time P1 Water,
-- and the Time P2 boss that activates the Water wave.
INSERT INTO loottable_entries
    (loottable_id, lootdrop_id, multiplier, probability, droplimit, mindrop, multiplier_min)
SELECT DISTINCT n.loottable_id, @water_bow_drop, 1, 2, 1, 1, 0
FROM npc_types n
JOIN loottable t ON t.id = n.loottable_id
WHERE n.id IN (216040, 216042, 216043, 216236, 216245, 216247, 223037, 223074)
  AND @water_bow_drop IS NOT NULL
  AND NOT EXISTS (
      SELECT 1 FROM npc_types other
      WHERE other.loottable_id = n.loottable_id
        AND other.id NOT IN (216040, 216042, 216043, 216236, 216245, 216247, 223037, 223074)
  )
ON DUPLICATE KEY UPDATE probability = VALUES(probability);
