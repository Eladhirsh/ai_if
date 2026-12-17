-- A demo of ai_if in a few queries. It takes about three minutes, most of it the large model's run.
-- Run it from the root of the repository, with Ollama running and the sample made:
--   ./build/release/duckdb < demo/demo.sql

.timer on
-- The demo empties its cache to start cold, so it keeps its own file and leaves .ai_if_cache.jsonl alone
SET ai_if_cache_path = 'demo/demo_cache.jsonl';
.print '1. Five reviews and their true labels (1 is positive)'
SELECT label, left(content, 70) AS review FROM 'data/reviews_500.parquet' LIMIT 5;

.print '2. The large model alone, on all 500 reviews'
SELECT ai_if_clear_cache(), ai_if_reset_stats();
SET ai_if_mode = 'large';
CREATE TABLE large_run AS
SELECT content, label, ai_if(content, 'The review is positive') AS positive
FROM 'data/reviews_500.parquet';
SELECT count(*) FILTER (positive) AS positive_reviews FROM large_run;
SELECT condition, small_calls, large_calls, round(model_seconds, 1) AS model_seconds FROM ai_if_stats();

.print '3. The cascade: the small model first, the large one only when needed'
SELECT ai_if_clear_cache(), ai_if_reset_stats();
SET ai_if_mode = 'cascade';
CREATE TABLE cascade_run AS
SELECT content, label, ai_if(content, 'The review is positive') AS positive
FROM 'data/reviews_500.parquet';
SELECT small_calls, large_calls, calibration_rows, small_decided, round(lo, 3) AS lo, round(hi, 3) AS hi,
       round(model_seconds, 1) AS model_seconds
FROM ai_if_stats();

.print '4. Agreement with the large model, and accuracy against the labels'
SELECT count(*) FILTER (c.positive = l.positive) AS agrees_with_large,
       count(*) FILTER (l.positive = (l.label = 1)) AS large_correct,
       count(*) FILTER (c.positive = (c.label = 1)) AS cascade_correct
FROM cascade_run c JOIN large_run l USING (content);

.print '5. The same query again: every answer comes from the cache'
SELECT ai_if_reset_stats();
SELECT count(*) AS positive_reviews FROM 'data/reviews_500.parquet' WHERE ai_if(content, 'The review is positive');
SELECT rows, cache_hits, small_calls, large_calls FROM ai_if_stats();

.print '6. A cheap filter first: only the short reviews reach a model'
SELECT ai_if_clear_cache(), ai_if_reset_stats();
SET ai_if_mode = 'small';
SELECT count(*) AS short_reviews FROM 'data/reviews_500.parquet' WHERE length(content) < 400;
SELECT count(*) AS short_positive_reviews
FROM 'data/reviews_500.parquet'
WHERE length(content) < 400 AND ai_if(content, 'The review is positive');
SELECT rows, small_calls FROM ai_if_stats();
