CREATE TEMP TABLE rows_hint_a (id int);
CREATE TEMP TABLE rows_hint_b (id int);

SET client_min_messages = warning;

INSERT INTO rows_hint_a SELECT generate_series(1, 10);
INSERT INTO rows_hint_b SELECT generate_series(1, 5);

ANALYZE rows_hint_a;
ANALYZE rows_hint_b;

CREATE OR REPLACE FUNCTION rows_hint_explain_has(sql text, pattern text)
RETURNS boolean
LANGUAGE plpgsql
AS $$
DECLARE
	line text;
BEGIN
	FOR line IN EXECUTE 'EXPLAIN ' || sql LOOP
		IF line LIKE pattern THEN
			RETURN true;
		END IF;
	END LOOP;
	RETURN false;
END;
$$;

SELECT rows_hint_explain_has(
	$$SELECT * FROM rows_hint_a a$$,
	$$%rows=10 width=%$$);

SELECT rows_hint_explain_has(
	$$SELECT /*+ rows(a #1) */ * FROM rows_hint_a a$$,
	$$%rows=1 width=%$$);

SELECT rows_hint_explain_has(
	$$SELECT /*+ rows(a +5) */ * FROM rows_hint_a a$$,
	$$%rows=15 width=%$$);

SELECT rows_hint_explain_has(
	$$SELECT /*+ rows(a -3) */ * FROM rows_hint_a a$$,
	$$%rows=7 width=%$$);

SELECT rows_hint_explain_has(
	$$SELECT /*+ rows(a *2) */ * FROM rows_hint_a a$$,
	$$%rows=20 width=%$$);

SELECT rows_hint_explain_has(
	$$SELECT /*+ rows(a b #1) */ * FROM rows_hint_a a JOIN rows_hint_b b USING (id)$$,
	$$%rows=1 width=%$$);

SELECT rows_hint_explain_has(
	$$SELECT /*+ rows(rows_hint_a #1) */ * FROM rows_hint_a a$$,
	$$%rows=10 width=%$$);

SELECT rows_hint_explain_has(
	$$SELECT /*+ rows(missing_alias #1) */ * FROM rows_hint_a a$$,
	$$%rows=10 width=%$$);
