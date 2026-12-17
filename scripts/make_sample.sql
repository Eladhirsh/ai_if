-- Writes data/reviews_500.parquet: 500 Amazon reviews with their true labels (1 is positive, 0 is negative).
-- Run it from the root of the repository:
--   mkdir -p data && ./build/release/duckdb < scripts/make_sample.sql
--
-- The reviews come from the test split of https://huggingface.co/datasets/fancyzhx/amazon_polarity. Sorting by a hash
-- picks the same 500 every time with DuckDB 2.0.1, in an order that has nothing to do with the label. Another version of
-- DuckDB may hash differently and pick other reviews, so the benchmark's numbers hold for this version's sample.

-- A DuckDB built from source looks for extensions in its own build folder, so name the official source
INSTALL httpfs FROM core;
LOAD httpfs;

COPY (
    SELECT label, title, content
    FROM 'hf://datasets/fancyzhx/amazon_polarity/amazon_polarity/test-00000-of-00001.parquet'
    ORDER BY hash(content)
    LIMIT 500
) TO 'data/reviews_500.parquet';

SELECT count(*) AS reviews, sum(label) AS positive, count(*) FILTER (length(content) < 400) AS under_400_characters
FROM 'data/reviews_500.parquet';
