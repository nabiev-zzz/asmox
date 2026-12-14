-- Work-area catalog isolation, identity stability and soft deactivation.
BEGIN;
DO $test$
DECLARE
    v_restaurant uuid;
    v_manager_user uuid;
    v_manager uuid;
    v_area uuid;
    v_count integer;
BEGIN
    INSERT INTO restaurants(name) VALUES ('Work Area Catalog Test') RETURNING id INTO v_restaurant;
    INSERT INTO users(email, display_name) VALUES ('work-area-manager@example.test', 'Work Area Manager') RETURNING id INTO v_manager_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant, v_manager_user, 'manager') RETURNING id INTO v_manager;

    INSERT INTO restaurant_work_areas(restaurant_id, code, display_name, created_by, updated_by)
    VALUES (v_restaurant, 'third-hall', '3-zal', v_manager, v_manager)
    RETURNING id INTO v_area;

    BEGIN
        INSERT INTO restaurant_work_areas(restaurant_id, code, display_name, created_by, updated_by)
        VALUES (v_restaurant, 'THIRD-HALL', 'Duplicate', v_manager, v_manager);
        RAISE EXCEPTION 'Case-insensitive duplicate code unexpectedly accepted';
    EXCEPTION WHEN unique_violation THEN NULL;
    END;

    BEGIN
        UPDATE restaurant_work_areas SET code = 'fourth-hall' WHERE id = v_area;
        RAISE EXCEPTION 'Work-area code unexpectedly changed';
    EXCEPTION WHEN check_violation THEN NULL;
    END;

    UPDATE restaurant_work_areas
       SET display_name = '3-zal (yangilangan)', is_active = false,
           updated_by = v_manager, updated_at = clock_timestamp()
     WHERE id = v_area;

    SELECT count(*) INTO v_count FROM restaurant_work_areas
     WHERE restaurant_id = v_restaurant AND id = v_area AND NOT is_active;
    IF v_count <> 1 THEN RAISE EXCEPTION 'Work area was not soft-deactivated'; END IF;
END;
$test$;
ROLLBACK;
