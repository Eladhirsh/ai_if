#include "cascade.hpp"

#include <algorithm>
#include <cmath>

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

//! The z with a normal probability of `confidence` below it, found by halving the interval: the normal distribution
//! function, erfc(-z / sqrt(2)) / 2, grows with z. A confidence of 0.5 or less gives 0, so the bound is the plain
//! share.
static double NormalQuantile(double confidence) {
	if (confidence <= 0.5) {
		return 0;
	}
	double low = 0, high = 10;
	for (int step = 0; step < 100; step++) {
		auto middle = (low + high) / 2;
		auto below_middle = std::erfc(-middle / std::sqrt(2.0)) / 2;
		if (below_middle < confidence) {
			low = middle;
		} else {
			high = middle;
		}
	}
	return high;
}

double AgreementLowerBound(idx_t agree, idx_t count, double confidence) {
	auto n = double(count);
	auto share = double(agree) / n;
	auto z = NormalQuantile(confidence);
	auto spread = z * std::sqrt(share * (1 - share) / n + z * z / (4 * n * n));
	return (share + z * z / (2 * n) - spread) / (1 + z * z / n);
}

Cutoffs ChooseCutoffs(vector<CalibrationRow> rows, double target, double confidence) {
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
		if (can_cut && count >= MIN_SUPPORT && AgreementLowerBound(agree, count, confidence) >= target) {
			cutoffs.lo = rows[i].p_small;
		}
	}

	// The same from the highest probability down, for yes
	agree = 0;
	for (idx_t i = rows.size(); i-- > 0;) {
		agree += rows[i].large_says_yes ? 1 : 0;
		auto count = rows.size() - i;
		bool can_cut = i == 0 || rows[i - 1].p_small < rows[i].p_small;
		if (can_cut && count >= MIN_SUPPORT && AgreementLowerBound(agree, count, confidence) >= target) {
			cutoffs.hi = rows[i].p_small;
		}
	}
	return cutoffs;
}

optional<Cutoffs> Calibration::Add(const CalibrationRow &row, idx_t rows_needed, double target, double confidence) {
	lock_guard<mutex> guard(lock);
	if (cutoffs) {
		// Another thread added the last row that was needed while the models judged this one
		return nullopt;
	}
	rows.push_back(row);
	return rows.size() >= rows_needed ? Finish(target, confidence) : nullopt;
}

optional<Cutoffs> Calibration::AddUnreadable(idx_t rows_needed, double target, double confidence) {
	lock_guard<mutex> guard(lock);
	if (cutoffs) {
		return nullopt;
	}
	unreadable++;
	return unreadable >= rows_needed ? Finish(target, confidence) : nullopt;
}

optional<Cutoffs> Calibration::Finish(double target, double confidence) {
	cutoffs = ChooseCutoffs(std::move(rows), target, confidence);
	return cutoffs;
}

optional<Cutoffs> Calibration::Learned() {
	lock_guard<mutex> guard(lock);
	return cutoffs;
}

} // namespace duckdb
