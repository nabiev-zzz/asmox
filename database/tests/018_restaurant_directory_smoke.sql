-- Smoke test the imported restaurant directory metadata and source identity.
BEGIN;
INSERT INTO restaurants(
    name, directory_source, directory_source_id, region, district, address,
    latitude, longitude, category, is_claimed
) VALUES (
    'ASMOX Directory Test', 'openstreetmap', 'node/987654321', 'Toshkent',
    'Chilonzor', 'Test ko‘chasi 1', 41.275, 69.203, 'restaurant', false
);
INSERT INTO restaurants(
    name, directory_source, directory_source_id, region, district, address,
    latitude, longitude, category, is_claimed
) VALUES (
    'ASMOX Directory Test Updated', 'openstreetmap', 'node/987654321', 'Toshkent',
    'Yunusobod', 'Test ko‘chasi 2', 41.300, 69.290, 'restaurant', false
)
ON CONFLICT (directory_source, directory_source_id)
WHERE directory_source IS NOT NULL AND directory_source_id IS NOT NULL
DO UPDATE SET name = EXCLUDED.name, district = EXCLUDED.district;
DO $$
BEGIN
    IF (SELECT count(*) FROM restaurants
        WHERE directory_source='openstreetmap' AND directory_source_id='node/987654321') <> 1 THEN
        RAISE EXCEPTION 'OSM source identity must remain unique';
    END IF;
    IF NOT EXISTS (SELECT 1 FROM restaurants WHERE directory_source_id='node/987654321'
                   AND name='ASMOX Directory Test Updated' AND is_claimed=false) THEN
        RAISE EXCEPTION 'Directory upsert must refresh place metadata without claiming the restaurant';
    END IF;
END $$;
ROLLBACK;
