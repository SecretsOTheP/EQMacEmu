-- Apply manually to update automatic quake scheduling (values are seconds).
-- Update existing overrides in all configured rulesets and ensure ruleset 1
-- has values if the server has been using its compiled defaults.
UPDATE rule_values
SET rule_value = CASE rule_name
    WHEN 'Quarm:QuakeMinVariance' THEN '345600'
    WHEN 'Quarm:QuakeMaxVariance' THEN '604800'
END
WHERE rule_name IN ('Quarm:QuakeMinVariance', 'Quarm:QuakeMaxVariance');

INSERT INTO rule_values (ruleset_id, rule_name, rule_value, notes)
VALUES
    (1, 'Quarm:QuakeMinVariance', '345600', '4 days'),
    (1, 'Quarm:QuakeMaxVariance', '604800', '7 days')
ON DUPLICATE KEY UPDATE rule_value = VALUES(rule_value);
