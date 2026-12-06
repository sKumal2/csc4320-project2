// workload.cpp - job workload formulas (spec Section 2).
#include "workload.hpp"

namespace {

// units = 1 + ((j + seed) mod 5), a value from 1 to 5.
// Shared by compute_result() and job_delay_ms() so the formula lives in one place.
int job_units(int job_id, int seed) {
	return 1 + ((job_id + seed) % 5);
}

}  // namespace

// payload = (37*j + 11*seed) mod 1000
// result  = payload * units + j
// 64-bit math: payload*units is at most 999*5, but result_sum over 10000
// jobs can pass the int range, so the whole chain stays long long.
long long compute_result(int job_id, int seed) {
	long long payload = (37LL * job_id + 11LL * seed) % 1000;
	return payload * job_units(job_id, seed) + job_id;
}

// How long a consumer "works" on a job: units * delay_ms milliseconds.
int job_delay_ms(int job_id, const Config& cfg) {
	return job_units(job_id, cfg.seed) * cfg.delay_ms;
}
