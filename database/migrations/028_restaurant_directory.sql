-- Nationwide restaurant directory metadata sourced from OpenStreetMap.
-- Imported places are unclaimed tenants until an authorized owner claims them.
BEGIN;

ALTER TABLE restaurants
    ADD COLUMN IF NOT EXISTS directory_source text,
    ADD COLUMN IF NOT EXISTS directory_source_id text,
    ADD COLUMN IF NOT EXISTS region text,
    ADD COLUMN IF NOT EXISTS district text,
    ADD COLUMN IF NOT EXISTS address text,
    ADD COLUMN IF NOT EXISTS latitude double precision,
    ADD COLUMN IF NOT EXISTS longitude double precision,
    ADD COLUMN IF NOT EXISTS category text,
    ADD COLUMN IF NOT EXISTS phone text,
    ADD COLUMN IF NOT EXISTS website text,
    ADD COLUMN IF NOT EXISTS source_updated_at timestamptz,
    ADD COLUMN IF NOT EXISTS is_claimed boolean NOT NULL DEFAULT true;

ALTER TABLE restaurants
    DROP CONSTRAINT IF EXISTS restaurants_directory_source_check;
ALTER TABLE restaurants
    ADD CONSTRAINT restaurants_directory_source_check
    CHECK (directory_source IS NULL OR directory_source IN ('openstreetmap'));

ALTER TABLE restaurants
    DROP CONSTRAINT IF EXISTS restaurants_directory_source_id_check;
ALTER TABLE restaurants
    ADD CONSTRAINT restaurants_directory_source_id_check
    CHECK ((directory_source IS NULL) = (directory_source_id IS NULL));

ALTER TABLE restaurants
    DROP CONSTRAINT IF EXISTS restaurants_latitude_check;
ALTER TABLE restaurants
    ADD CONSTRAINT restaurants_latitude_check
    CHECK (latitude IS NULL OR latitude BETWEEN -90 AND 90);

ALTER TABLE restaurants
    DROP CONSTRAINT IF EXISTS restaurants_longitude_check;
ALTER TABLE restaurants
    ADD CONSTRAINT restaurants_longitude_check
    CHECK (longitude IS NULL OR longitude BETWEEN -180 AND 180);

CREATE UNIQUE INDEX IF NOT EXISTS restaurants_directory_source_id_uq
    ON restaurants(directory_source, directory_source_id)
    WHERE directory_source IS NOT NULL AND directory_source_id IS NOT NULL;

CREATE INDEX IF NOT EXISTS restaurants_directory_search_idx
    ON restaurants(lower(name) text_pattern_ops)
    WHERE is_active = true;

COMMIT;
