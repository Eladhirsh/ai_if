#pragma once

#include "duckdb.hpp"
#include "duckdb/common/mutex.hpp"
#include "duckdb/common/optional.hpp"

namespace duckdb {

//! The small model is trusted on one side only if at least this many calibration rows lie there
static constexpr idx_t MIN_SUPPORT = 10;

//! A row that both models answered
struct CalibrationRow {
	double p_small;
	bool large_says_yes;
};

//! Where the small model's word is good enough: it is a no at or below lo, and a yes at or above hi. A side without a
//! cutoff never trusts the small model.
struct Cutoffs {
	optional<double> lo;
	optional<double> hi;

	//! Whether the small model can decide anything at all
	bool TrustSmallModel() const {
		return lo || hi;
	}
	//! The answer, or nothing if the large model has to decide
	optional<bool> Decide(double p_small) const;
};

//! How sure, at the given confidence, we can be that the small model agrees with the large one at least this often,
//! after it agreed on `agree` of `count` rows: the lower end of a one-sided Wilson score interval. At a confidence of
//! 0.5 it is the plain share, agree / count.
double AgreementLowerBound(idx_t agree, idx_t count, double confidence);

//! The cutoffs that let the small model decide as many rows as possible, while the lower bound on its agreement with
//! the large model meets the target on each side
Cutoffs ChooseCutoffs(vector<CalibrationRow> rows, double target, double confidence);

//! What one query has learned about one condition. All threads of the query share it.
class Calibration {
public:
	//! Adds a row. With enough rows, chooses the cutoffs and returns them, which happens once.
	optional<Cutoffs> Add(const CalibrationRow &row, idx_t rows_needed, double target, double confidence);
	//! Counts a row that a model could not judge. After as many of them as rows are needed, calibration ends with what
	//! there is, so that a model that never says yes or no is not asked forever.
	optional<Cutoffs> AddUnreadable(idx_t rows_needed, double target, double confidence);

	//! Nothing until there are enough rows
	optional<Cutoffs> Learned();

private:
	optional<Cutoffs> Finish(double target, double confidence);

	mutex lock;
	vector<CalibrationRow> rows;
	idx_t unreadable = 0;
	optional<Cutoffs> cutoffs;
};

} // namespace duckdb
