#include "mdLib/mdhardware.h"
#include "mdLib/mdpanel.h"
#include "mdLib/mdtypes.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

// Headless CPU benchmark for the MD/MM machine core, not a test: it prints the CPU time one second
// of audio costs while idle and while every track is being triggered.
//   mdmmPerfBench md|mm [activeSeconds=20] [blockFrames=128] [dumpFile]
// dumpFile receives the left channel of the active phase as raw 32 bit floats, to compare two builds.
// Firmware comes from GEARMULATOR_MD_FIRMWARE_BIN / GEARMULATOR_MM_FIRMWARE_BIN.

namespace
{
	struct Phase
	{
		double cpuMs = 0.0;
		double wallMs = 0.0;
		double energy = 0.0;
		uint64_t frames = 0;
	};

	class Bench
	{
	public:
		Bench(md::Hardware& _hardware, const md::MachineModel _model, const uint32_t _block)
			: m_hardware(_hardware), m_model(_model), m_block(_block)
		{
			for(auto& channel : m_channels)
				channel.resize(_block);
			for(size_t c = 0; c < m_channels.size(); ++c)
				m_outputs[c] = m_channels[c].data();
		}

		Phase run(const uint32_t _seconds, const bool _active, std::FILE* const _dump = nullptr)
		{
			Phase phase;
			const auto stepFrames = md::g_samplerate / 8;	// 16th notes at 120 bpm
			const uint64_t total = static_cast<uint64_t>(_seconds) * md::g_samplerate;
			uint64_t nextStep = 0;
			uint32_t step = 0;

			const auto wallStart = std::chrono::steady_clock::now();
			const auto cpuStart = std::clock();
			while(phase.frames < total)
			{
				if(_active && phase.frames >= nextStep)
				{
					trigger(step++);
					nextStep += stepFrames;
				}
				m_hardware.processAudio(m_outputs, m_block, 0);
				if(_dump)
					std::fwrite(m_channels[0].data(), sizeof(float), m_block, _dump);
				for(size_t c = 0; c < 2; ++c)
					for(const auto v : m_channels[c])
						phase.energy += static_cast<double>(v) * v;
				phase.frames += m_block;
			}
			phase.cpuMs = 1000.0 * static_cast<double>(std::clock() - cpuStart) / CLOCKS_PER_SEC;
			phase.wallMs = std::chrono::duration<double, std::milli>(
				std::chrono::steady_clock::now() - wallStart).count();
			return phase;
		}

	private:
		void trigger(const uint32_t _step)
		{
			if(m_model == md::MachineModel::Monomachine)
			{
				// A three note chord on each of the six tracks, restruck every half bar
				const bool on = (_step & 7) == 0;
				const bool off = (_step & 7) == 6;
				if(!on && !off)
					return;
				for(uint8_t channel = 0; channel < 6; ++channel)
					for(const uint8_t note : {48, 55, 64})
						m_hardware.sendMidi({synthLib::MidiEventSource::Host,
							static_cast<uint8_t>((on ? synthLib::M_NOTEON : synthLib::M_NOTEOFF) | channel),
							static_cast<uint8_t>(note + channel), static_cast<uint8_t>(on ? 100 : 0), 0});
				return;
			}

			// Four of the sixteen tracks per step, all of them every quarter note. A panel packet is the
			// state of a whole row, so the triggers of one row go out together.
			std::map<uint8_t, uint8_t> rows;
			for(uint32_t t = 0; t < 16; ++t)
			{
				const auto packet = md::panelPacket(m_model, static_cast<md::PanelControl>(
					static_cast<uint32_t>(md::PanelControl::Trigger1) + t));
				if(!packet)
					continue;
				rows[packet->row] |= (t & 3) == (_step & 3) ? packet->mask : 0;
			}
			for(const auto& [row, mask] : rows)
				m_hardware.sendPanelEvent(row, mask);
		}

		md::Hardware& m_hardware;
		const md::MachineModel m_model;
		const uint32_t m_block;
		std::array<std::vector<float>, 6> m_channels;
		synthLib::TAudioOutputs m_outputs{};
	};

	void print(const char* const _name, const Phase& _phase)
	{
		const double seconds = static_cast<double>(_phase.frames) / md::g_samplerate;
		std::printf("%-6s %7.1f ms CPU per second of audio (%.1f%% of one core, wall %.1f ms/s), rms %.5f\n",
			_name, _phase.cpuMs / seconds, _phase.cpuMs / seconds / 10.0, _phase.wallMs / seconds,
			std::sqrt(_phase.energy / static_cast<double>(_phase.frames * 2)));
	}
}

int main(const int _argc, char** _argv)
{
	const std::string which = _argc > 1 ? _argv[1] : "md";
	const auto model = which == "mm" ? md::MachineModel::Monomachine : md::MachineModel::Machinedrum;
	const uint32_t seconds = _argc > 2 ? static_cast<uint32_t>(std::atoi(_argv[2])) : 20;
	const uint32_t block = _argc > 3 ? static_cast<uint32_t>(std::atoi(_argv[3])) : 128;

	const auto* const path = std::getenv(model == md::MachineModel::Monomachine
		? "GEARMULATOR_MM_FIRMWARE_BIN" : "GEARMULATOR_MD_FIRMWARE_BIN");
	if(path == nullptr || *path == '\0' || seconds == 0 || block == 0)
	{
		std::puts("usage: mdmmPerfBench md|mm [activeSeconds] [blockFrames], firmware in GEARMULATOR_M{D,M}_FIRMWARE_BIN");
		return 77;
	}

	std::ifstream file(path, std::ios::binary);
	const std::vector<uint8_t> rom{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	md::Hardware hardware(rom, path, model);
	if(!hardware.isValid())
	{
		std::puts("mdmmPerfBench: the firmware did not give a valid machine");
		return 1;
	}

	// A machine without stored flash runs its first-boot initialization, about 15 s of machine time
	uint32_t waited = 0;
	while(!hardware.isFirmwareMidiReady() && waited < md::g_samplerate * 30)
	{
		hardware.advance(64);
		waited += 64;
	}
	for(uint32_t f = 0; f < md::g_samplerate * 20; f += 64)
		hardware.advance(64);

	Bench bench(hardware, model, block);
	std::printf("mdmmPerfBench %s, %u frame blocks\n", which.c_str(), block);
	print("idle", bench.run(10, false));
	auto* const dump = _argc > 4 ? std::fopen(_argv[4], "wb") : nullptr;
	print("active", bench.run(seconds, true, dump));
	if(dump)
		std::fclose(dump);
	return 0;
}
