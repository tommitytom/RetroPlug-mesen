#pragma once
#include "pch.h"
#include "NES/APU/SquareChannel.h"
#include "NES/APU/BaseExpansionAudio.h"
#include "NES/APU/NesApu.h"
#include "NES/NesConsole.h"
#include "NES/NesMemoryManager.h"
#include "NES/NesExpansionAudioState.h"

class Mmc5Square : public SquareChannel
{
	int8_t _currentOutput = 0;

private:
	virtual void InitializeSweep(uint8_t regValue) override
	{
		//"$5001 has no effect. The MMC5 pulse channels will not sweep, as they have no sweep unit."
	}

	//The output latch has to follow a register write, not wait for the next timer expiry. $5003/$5007 resets
	//the duty phase, and on hardware that reset IS an output transition. Without refreshing here, a phase
	//reset repeated faster than the note's period walks _dutyPos through the same few steps every time and
	//the level never moves - the channel goes silent. That is emulator-only: on a real NES + Everdrive N8
	//the MMC5 pulse holds full level at every reset rate down to reload 1, and the reset rate becomes the
	//audible pitch. (Measured; it is why BlipToaster floors its MMC5 MOD rate. See mmc5-mod-hack.test.ts.)
	virtual void UpdateOutputAfterWrite() override
	{
		//Mirrors RunChannel's expression - no IsMuted() check, since "frequency values less than 8 do not
		//silence the MMC5 pulse channels".
		_currentOutput = _dutySequences[_duty][_dutyPos] * _envelope.GetVolume();
	}

	//Whether a $5003/$5007 write restarts the duty sequencer. nesdev says the MMC5's phase reset is "the
	//same as their APU counterparts"; an Everdrive N8 Pro does NOT do that, and this is switchable because
	//RetroPlug's default follows the N8 (see coreRoles.ts - NES music is played back through one).
	//
	//Measured first, with BlipToaster's MOD hack (a $5003 rewrite from the idle loop) sweeping the reset rate
	//from reload 128 down to 1, on C4 and C2. The 2A03 pulse skews its duty hard - to 0.067 at C2, a 6%
	//pulse train - and loses 7.2 dB with it, and this core reproduces that closely (0.061, -5.2 dB). The
	//MMC5 pulse instead held duty at 0.500 at EVERY rate with no level change at all; only its pitch moved.
	//
	//Then confirmed in krikzz's published RTL (edn8-pro-pub fpga/005/snd_mmc5.sv), which settles it: in
	//module `pulse`, duty_ctr is assigned in exactly ONE place -
	//    always @(posedge freq_clk) if(!silent) duty_ctr <= duty_ctr + 1;
	//so no register write ever clears it. A write to reg 3 instead forces the freq_ctr reload branch,
	//    if(freq_ctr != 0 & !regs_we3) freq_ctr <= freq_ctr - 1; else begin freq_clk <= !freq_clk; ... end
	//toggling freq_clk and thereby ADVANCING the sequencer by a step. That is the whole effect: extra
	//steps, so the waveform runs faster (pitch rises) while its shape is untouched (duty stays 50%, level
	//stays put) - exactly the measurements above.
	//
	//What a real MMC5 does is still unknown; the wiki predicts the 2A03's behaviour and no MMC5 cartridge
	//was available to check. "chip" is that prediction, "n8" is the verified cartridge.
	virtual bool ResetsPhaseOnWrite() override
	{
		return _console->GetNesConfig().Mmc5PulsePhaseReset;
	}

public:
	Mmc5Square(NesConsole* console) : SquareChannel(AudioChannel::MMC5, console, false)
	{
		_currentOutput = 0;
		_isMmc5Square = true;
		Reset(false);
	}

	int8_t GetOutput()
	{
		return _currentOutput;
	}

	//RetroPlug: lazy MMC5: cycles until RunChannel's next expiry, and a bulk countdown that stops short of it.
	uint16_t CyclesToExpiry() { return _timer.GetTimer(); }
	void SkipCycles(uint16_t n) { _timer.SetTimer(_timer.GetTimer() - n); }

	//A channel whose level is 0 and stays 0 (volume 0) still walks its duty sequencer on every expiry, but no expiry
	//can change its output, so n cycles of it are computed rather than stepped.
	bool IsSilent() { return _currentOutput == 0 && _envelope.GetVolume() == 0; }
	void AdvanceSilent(uint32_t n)
	{
		const uint32_t timer = _timer.GetTimer();
		const uint32_t period = _timer.GetPeriod();
		if(n <= timer) {
			_timer.SetTimer((uint16_t)(timer - n));
			return;
		}
		const uint32_t m = n - (timer + 1);  //cycles left after the first expiry
		const uint32_t expiries = 1 + m / (period + 1);
		_dutyPos = (_dutyPos - expiries) & 0x07;
		_timer.SetTimer((uint16_t)(period - m % (period + 1)));
	}

	void RunChannel()
	{
		if(_timer.GetTimer() == 0) {
			_dutyPos = (_dutyPos - 1) & 0x07;
			//"Frequency values less than 8 do not silence the MMC5 pulse channels; they can output ultrasonic frequencies."
			_currentOutput = _dutySequences[_duty][_dutyPos] * _envelope.GetVolume();
			_timer.SetTimer(_timer.GetPeriod());
		} else {
			_timer.SetTimer(_timer.GetTimer() - 1);
		}
	}
};

class Mmc5Audio : public BaseExpansionAudio
{
private:
	Mmc5Square _square1;
	Mmc5Square _square2;
	int16_t _audioCounter = 0;
	int16_t _lastOutput = 0;

	bool _pcmReadMode = false;
	bool _pcmIrqEnabled = false;
	uint8_t _pcmOutput = 0;

	//RetroPlug: lazy MMC5: the first APU cycle of the current frame not yet replayed.
	uint32_t _nextStamp = 0;

protected:
	void Serialize(Serializer& s) override
	{
		//RetroPlug: the chip catches up first, saving or loading: a saved state holds the chip as of now, and on a
		//load the old chip's pending cycles still happened (the per-cycle chip had already sent their deltas). After
		//a load the console has already restored the APU (NesConsole::Serialize restores it before the mapper), so
		//the replay point re-anchors to the APU's cycle: nothing before it is pending for the loaded chip.
		Flush();
		BaseExpansionAudio::Serialize(s);

		SV(_square1);
		SV(_square2);
		SV(_audioCounter); SV(_lastOutput); SV(_pcmReadMode); SV(_pcmIrqEnabled); SV(_pcmOutput);

		if(!s.IsSaving()) { //RetroPlug: lazy MMC5, a load re-anchors the replay point
			_nextStamp = _console->GetApu()->GetCurrentCycle();
		}
	}

	//RetroPlug: lazy MMC5. The per-cycle path the base class's Clock() drives; the mapper no longer calls it (see
	//Flush), but the base class requires it, and it is the same body at the cycle the APU is on.
	void ClockAudio() override
	{
		//A caller that still clocks per cycle (the NSF mapper) keeps the replay point in step, so a register access's
		//Flush finds nothing pending rather than running these cycles a second time.
		const uint32_t cycle = _console->GetApu()->GetCurrentCycle();
		ClockOne(cycle);
		_nextStamp = cycle + 1;
	}

	//One CPU cycle of the chip, its output change stamped at `stamp`: the original ClockAudio body.
	void ClockOne(uint32_t stamp) //RetroPlug: lazy MMC5
	{
		_audioCounter--;
		_square1.RunChannel();
		_square2.RunChannel();
		if(_audioCounter <= 0) {
			//~240hz envelope/length counter
			_audioCounter = _console->GetMasterClockRate() / 240;
			_square1.TickLengthCounter();
			_square1.TickEnvelope();
			_square2.TickLengthCounter();
			_square2.TickEnvelope();
		}

		//"The sound output of the square channels are equivalent in volume to the corresponding APU channels"
		//"The polarity of all MMC5 channels is reversed compared to the APU."
		int16_t summedOutput = -(_square1.GetOutput() + _square2.GetOutput() + _pcmOutput);
		if(summedOutput != _lastOutput) {
			//RetroPlug: lazy MMC5, stamped at its own cycle
			_console->GetApu()->AddExpansionAudioDeltaAt(AudioChannel::MMC5, stamp, summedOutput - _lastOutput);
			_lastOutput = summedOutput;
		}

		_square1.ReloadLengthCounter();
		_square2.ReloadLengthCounter();
	}

public:
	Mmc5Audio(NesConsole* console) : BaseExpansionAudio(console), _square1(console), _square2(console)
	{
		_audioCounter = 0;
		_lastOutput = 0;
		_pcmReadMode = false;
		_pcmIrqEnabled = false;
		_pcmOutput = 0;
	}

	//RetroPlug: lazy MMC5: the APU just zeroed its frame-relative counter; stamps start over at 0.
	void OnApuFrameEnd() { _nextStamp = 0; }

	//Replay the cycles since _nextStamp, up to the APU's current cycle. The chip runs on exactly the cycles the APU
	//counts (both are clocked only while the APU is enabled, and the mapper is clocked first each cycle), so the
	//APU's counter IS the pending count. Between events (a timer expiry on either pulse, the 240 Hz tick) a cycle
	//changes nothing but three countdowns, so those stretches are skipped in one step; every other cycle runs
	//ClockOne, stamped at the cycle it belongs to.
	void Flush()
	{
		const uint32_t now = _console->GetApu()->GetCurrentCycle();
		if(now <= _nextStamp) {
			_nextStamp = now;  //nothing pending
			return;
		}
		uint32_t k = now - _nextStamp;
		uint32_t t = _nextStamp;
		_nextStamp = now;

		//The first cycle always runs exactly: it is where a register write's output change and the length
		//counter's deferred reload land.
		ClockOne(t++);
		k--;
		while(k > 0) {
			const bool silent1 = _square1.IsSilent();
			const bool silent2 = _square2.IsSilent();
			uint32_t n = k;
			if(!silent1) n = std::min<uint32_t>(n, _square1.CyclesToExpiry());
			if(!silent2) n = std::min<uint32_t>(n, _square2.CyclesToExpiry());
			n = std::min<uint32_t>(n, _audioCounter > 1 ? (uint32_t)(_audioCounter - 1) : 0);
			if(n > 0) {
				if(silent1) _square1.AdvanceSilent(n); else _square1.SkipCycles((uint16_t)n);
				if(silent2) _square2.AdvanceSilent(n); else _square2.SkipCycles((uint16_t)n);
				_audioCounter -= (int16_t)n;
				t += n;
				k -= n;
			} else {
				ClockOne(t++);
				k--;
			}
		}
	}

	uint8_t ReadRegister(uint16_t addr)
	{
		Flush(); //RetroPlug: lazy MMC5, the chip catches up before it is observed
		switch(addr) {
			case 0x5010:
				//TODO: PCM IRQ
				return 0;

			case 0x5015:
				uint8_t status = 0;
				status |= _square1.GetStatus() ? 0x01 : 0x00;
				status |= _square2.GetStatus() ? 0x02 : 0x00;
				return status;
		}

		return _console->GetMemoryManager()->GetOpenBus();
	}

	void WriteRegister(uint16_t addr, uint8_t value)
	{
		Flush(); //RetroPlug: lazy MMC5, the chip catches up before it is observed
		switch(addr) {
			case 0x5000: case 0x5001: case 0x5002: case 0x5003:
				_square1.WriteRam(addr, value);
				break;

			case 0x5004: case 0x5005: case 0x5006: case 0x5007:
				_square2.WriteRam(addr, value);
				break;

			case 0x5010:
				//TODO: Read mode & PCM IRQs are not implemented
				_pcmReadMode = (value & 0x01) == 0x01;
				_pcmIrqEnabled = (value & 0x80) == 0x80;
				break;

			case 0x5011:
				if(!_pcmReadMode) {
					if(value != 0) {
						_pcmOutput = value;
					}
				}
				break;

			case 0x5015:
				_square1.SetEnabled((value & 0x01) == 0x01);
				_square2.SetEnabled((value & 0x02) == 0x02);
				break;
		}
	}

	//RetroPlug: the decoded snapshot the host's getExpansionAudioState serves for an MMC5 cart -
	//[pulse1, pulse2, pcm]. The pulses read like the 2A03's: the programmed 11-bit period, its decoded
	//Hz, the duty, and `Volume` = the envelope's effective output (what the mixer multiplies by, 0 once
	//the length counter is out). The PCM "channel" carries the 8-bit $5011 DAC level in OutputLevel and
	//that level scaled to 0-15 in Volume; it is Enabled while write mode is selected ($5010 bit 0 clear).
	NesExpansionAudioState GetState()
	{
		Flush(); //RetroPlug: lazy MMC5, the chip catches up before it is observed
		NesExpansionAudioState state;
		state.chip = "mmc5";
		for(Mmc5Square* sq : { &_square1, &_square2 }) {
			ApuSquareState s = sq->GetState();
			NesExpansionAudioChannel c;
			c.Enabled     = s.Enabled;
			c.Volume      = (uint8_t)(s.LengthCounter.Counter > 0 ? (s.Envelope.ConstantVolume ? s.Envelope.Volume : s.Envelope.Counter) : 0);
			c.OutputLevel = (uint32_t)std::abs((int)sq->GetOutput());
			c.Period      = s.Period;
			c.Frequency   = s.Period > 0 ? s.Frequency : 0.0;
			c.Duty        = s.Duty;
			state.channels.push_back(c);
		}
		NesExpansionAudioChannel pcm;
		pcm.Enabled     = !_pcmReadMode;
		pcm.Volume      = (uint8_t)((_pcmOutput * 15 + 127) / 255);
		pcm.OutputLevel = _pcmOutput;
		state.channels.push_back(pcm);
		return state;
	}

	void GetMapperStateEntries(vector<MapperStateEntry>& entries)
	{
		Flush(); //RetroPlug: lazy MMC5, the chip catches up before it is observed
		ApuSquareState sq1 = _square1.GetState();
		ApuSquareState sq2 = _square2.GetState();

		entries.push_back(MapperStateEntry("$5000-$5015", "MMC5 Audio"));

		entries.push_back(MapperStateEntry("$5000-$5003", "MMC5 Square 1"));

		entries.push_back(MapperStateEntry("$5000.0-3", "Envelope Volume", sq1.Envelope.Volume, MapperStateValueType::Number8));
		entries.push_back(MapperStateEntry("$5000.4", "Envelope - Constant Volume", sq1.Envelope.ConstantVolume));
		entries.push_back(MapperStateEntry("$5000.5", "Length Counter - Halted", sq1.LengthCounter.Halt));
		entries.push_back(MapperStateEntry("$5000.6-7", "Duty", sq1.Duty, MapperStateValueType::Number8));

		entries.push_back(MapperStateEntry("$5002/$5003.0-2", "Period", sq1.Period, MapperStateValueType::Number16));
		entries.push_back(MapperStateEntry("$5003.3-7", "Length Counter - Reload Value", sq1.LengthCounter.ReloadValue, MapperStateValueType::Number16));

		entries.push_back(MapperStateEntry("--", "Enabled", sq1.Enabled));
		entries.push_back(MapperStateEntry("--", "Timer", sq1.Timer, MapperStateValueType::Number16));
		entries.push_back(MapperStateEntry("--", "Frequency", std::to_string(sq1.Frequency) + " Hz"));
		entries.push_back(MapperStateEntry("--", "Duty Position", sq1.DutyPosition, MapperStateValueType::Number8));

		entries.push_back(MapperStateEntry("--", "Length Counter - Counter", sq1.LengthCounter.Counter, MapperStateValueType::Number8));

		entries.push_back(MapperStateEntry("--", "Envelope - Counter", sq1.Envelope.Counter, MapperStateValueType::Number8));
		entries.push_back(MapperStateEntry("--", "Envelope - Divider", sq1.Envelope.Divider, MapperStateValueType::Number8));

		entries.push_back(MapperStateEntry("--", "Output", sq1.OutputVolume, MapperStateValueType::Number8));

		entries.push_back(MapperStateEntry("$5004-$5007", "MMC5 Square 2"));

		entries.push_back(MapperStateEntry("$5004.0-3", "Envelope Volume", sq2.Envelope.Volume, MapperStateValueType::Number8));
		entries.push_back(MapperStateEntry("$5004.4", "Envelope - Constant Volume", sq2.Envelope.ConstantVolume));
		entries.push_back(MapperStateEntry("$5004.5", "Length Counter - Halted", sq2.LengthCounter.Halt));
		entries.push_back(MapperStateEntry("$5004.6-7", "Duty", sq2.Duty, MapperStateValueType::Number8));

		entries.push_back(MapperStateEntry("$5005/$5006.0-2", "Period", sq2.Period, MapperStateValueType::Number16));
		entries.push_back(MapperStateEntry("$5006.3-7", "Length Counter - Reload Value", sq2.LengthCounter.ReloadValue, MapperStateValueType::Number16));

		entries.push_back(MapperStateEntry("--", "Enabled", sq2.Enabled));
		entries.push_back(MapperStateEntry("--", "Timer", sq2.Timer, MapperStateValueType::Number16));
		entries.push_back(MapperStateEntry("--", "Frequency", std::to_string(sq2.Frequency) + " Hz"));
		entries.push_back(MapperStateEntry("--", "Duty Position", sq2.DutyPosition, MapperStateValueType::Number8));

		entries.push_back(MapperStateEntry("--", "Length Counter - Counter", sq2.LengthCounter.Counter, MapperStateValueType::Number8));

		entries.push_back(MapperStateEntry("--", "Envelope - Counter", sq2.Envelope.Counter, MapperStateValueType::Number8));
		entries.push_back(MapperStateEntry("--", "Envelope - Divider", sq2.Envelope.Divider, MapperStateValueType::Number8));

		entries.push_back(MapperStateEntry("--", "Output", sq2.OutputVolume, MapperStateValueType::Number8));

		entries.push_back(MapperStateEntry("$5010-$5011", "PCM"));
		entries.push_back(MapperStateEntry("$5010.0", "PCM Read Mode", _pcmReadMode));
		entries.push_back(MapperStateEntry("$5010.7", "PCM IRQ Enabled", _pcmIrqEnabled));
		entries.push_back(MapperStateEntry("$5011", "PCM Output", _pcmOutput, MapperStateValueType::Number8));
	}
};
