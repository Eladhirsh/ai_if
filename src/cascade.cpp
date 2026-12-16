#include "cascade.hpp"

#include <algorithm>

namespace duckdb {

optional<bool> Cutoffs::Decide(double p_small) const {
	bool yes = hi && p_small >= *hi;
	bool no = lo && p_small <= *lo;
	if (yes == no) {
		// Between the cutoffs, or on the trusted side of both
		return nullopt;
	}
	return yes;
}

Cutoffs ChooseCutoffs(vector<CalibrationRow> rows, double target) {
	std::sort(rows.begin(), rows.end(),
	          [](const CalibrationRow &a, const CalibrationRow &b) { return a.p_small < b.p_small; });
	Cutoffs cutoffs;

	// Walk up from the lowest probability. The last place where enough of the rows so far are a no is the best cutoff.
	idx_t agree = 0;
	for (idx_t i = 0; i < rows.size(); i++) {
		agree += rows[i].large_says_yes ? 0 : 1;
		auto count = i + 1;
		// Rows with the same probability stay together
		bool can_cut = i + 1 == rows.size() || rows[i + 1].p_small > rows[i].p_small;
		if (can_cut && count >= MIN_SUPPORT && double(agree) / double(count) >= target) {
			cutoffs.lo = rows[i].p_small;
		}
	}

	// The same from the highest probability down, for yes
	agree = 0;
	for (idx_t i = rows.size(); i-- > 0;) {
		agree += rows[i].large_says_yes ? 1 : 0;
		auto count = rows.size() - i;
		bool can_cut = i == 0 || rows[i - 1].p_small < rows[i].p_small;
		if (can_cut && count >= MIN_SUPPORT && double(agree) / double(count) >= target) {
			cutoffs.hi = rows[i].p_small;
		}
	}
	return cutoffs;
}

optional<Cutoffs> Calibration::Add(const CalibrationRow &row, idx_t rows_needed, double target) {
	lock_guard<mutex> guard(lock);
	if (cutoffs) {
		// Another thread added the last row that was needed while the models judged this one
		return nullopt;
	}
	rows.push_back(row);
	return rows.size() >= rows_needed ? Finish(target) : nullopt;
}

optional<Cutoffs> Calibration::AddUnreadable(idx_t rows_needed, double target) {
	lock_guard<mutex> guard(lock);
	if (cutoffs) {
		return nullopt;
	}
	unreadable++;
	return unreadable >= rows_needed ? Finish(target) : nullopt;
}

optional<Cutoffs> Calibration::Finish(double target) {
	cutoffs = ChooseCutoffs(std::move(rows), target);
	return cutoffs;
}

optional<Cutoffs> Calibration::Learned() {
	lock_guard<mutex> guard(lock);
	return cutoffs;
}

} // namespace duckdb
