-- Make Yaulp clickies instant and allow the two equip-only clicks from inventory.
-- Type 5 retains the item class and click level restrictions.
UPDATE items SET casttime = 0, clicktype = 5
WHERE id = 1444 AND clickeffect = 210;
UPDATE items SET casttime = 0, clicktype = 5
WHERE id = 4564 AND clickeffect = 43;
UPDATE items SET casttime = 0
WHERE id = 25024 AND clickeffect = 43;

-- Yttrium Studded Leather Boots: reduce self-only Spirit of Wolf to five seconds.
UPDATE items SET casttime = 5000
WHERE id = 7871 AND clickeffect = 1776;
