#pragma once

#include "mdtypes.h"

#include <cstddef>
#include <cstdint>

namespace md
{
	// Scheduling and host-port limits used to interleave the ColdFire and two
	// DSPs on one host thread. These values preserve the current runtime
	// behavior; keeping them together makes model differences and units explicit.
	struct TransportPolicy
	{
		double backgroundQuantumMicroseconds;
		uint64_t catchUpMaxDspCycles;
		size_t hostReceiveIrqMinWords;
		size_t hostReceiveQueueCapacityWords;
		size_t hostTransmitBackpressureThresholdWords;
		uint64_t hostTransmitBackpressureReleaseUcCycles;
		bool exactEssiCycleDeadlines;
	};

	constexpr TransportPolicy transportPolicy(const MachineModel _model)
	{
		// The Monomachine quantum bounds how far the ColdFire and a DSP drift apart between two host
		// accesses. At 30 us about 3% of the notes struck 100 ms after a track level change still
		// played at the old level (0.5% at 15 us); at 10 us and below none did in 2000 tries. 5 us
		// leaves a margin and costs no measurable CPU (mdmmPerfBench).
		return _model == MachineModel::Monomachine
			? TransportPolicy{5.0, 100'000, 1, 16, 4, 200'000, true}
			: TransportPolicy{125.0, 100'000, 3, 16, 4, 200'000, false};
	}
}
