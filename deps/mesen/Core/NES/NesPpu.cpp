#include "pch.h"

#include <type_traits> //RetroPlug: fast video: RpPlanFrame's PPU-kind check

#include "Utilities/Serializer.h"

#include "NES/NesPpu.h"
#include "NES/NesCpu.h"
#include "NES/APU/NesApu.h"
#include "NES/NesMemoryManager.h"
#include "NES/NesConsole.h"
#include "NES/NesControlManager.h"
#include "NES/BaseMapper.h"
#include "NES/NesConstants.h"
#include "NES/NesDefaultVideoFilter.h"

#include "NES/DefaultNesPpu.h"
#include "NES/NsfPpu.h"
#include "NES/HdPacks/HdNesPpu.h"
#include "NES/HdPacks/HdBuilderPpu.h"

#include "Debugger/Debugger.h"
#include "Shared/EmuSettings.h"
#include "Shared/Video/VideoDecoder.h"
#include "Shared/RewindManager.h"
#include "Shared/NotificationManager.h"
#include "Shared/RenderedFrame.h"
#include "Shared/MemoryOperationType.h"

#include "Shared/EventType.h"

template<class T> NesPpu<T>::NesPpu(NesConsole* console)
{
	_console = console;
	_emu = console->GetEmulator();
	_mapper = console->GetMapper();
	_masterClock = 0;
	_masterClockDivider = 4;
	_settings = _emu->GetSettings();

	_outputBuffers[0] = new uint16_t[256 * 240];
	_outputBuffers[1] = new uint16_t[256 * 240];

	_currentOutputBuffer = _outputBuffers[0];
	memset(_outputBuffers[0], 0, 256 * 240 * sizeof(uint16_t));
	memset(_outputBuffers[1], 0, 256 * 240 * sizeof(uint16_t));

	if(_emu->GetSettings()->GetNesConfig().RamPowerOnState == RamState::Random) {
		_console->InitializeRam(_paletteRam, 0x20);
		for(int i = 0; i < 0x20; i++) {
			_paletteRam[i] &= 0x3F;
		}
	} else {
		//When not using random ram, use a static state at power on (matches blargg's old palette test rom)
		constexpr uint8_t paletteRamBootValues[0x20] { 
			0x09, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x0D, 0x08, 0x10, 0x08, 0x24, 0x00, 0x00, 0x04, 0x2C,
			0x09, 0x01, 0x34, 0x03, 0x00, 0x04, 0x00, 0x14, 0x08, 0x3A, 0x00, 0x02, 0x00, 0x20, 0x2C, 0x08
		};
		memcpy(_paletteRam, paletteRamBootValues, sizeof(_paletteRam));
	}

	//This should (presumably) persist across resets
	memset(_corruptOamRow, 0, sizeof(_corruptOamRow));
	
	//'v' is not cleared on reset, but it set to 0 on power on
	_videoRamAddr = 0;

	_emu->RegisterMemory(MemoryType::NesSpriteRam, _spriteRam, sizeof(_spriteRam));
	_emu->RegisterMemory(MemoryType::NesSecondarySpriteRam, _secondarySpriteRam, sizeof(_secondarySpriteRam));
	_emu->RegisterMemory(MemoryType::NesPaletteRam, _paletteRam, sizeof(_paletteRam));
	
	_console->InitializeRam(_spriteRam, 0x100);
	_console->InitializeRam(_secondarySpriteRam, 0x20);

	UpdateTimings(ConsoleRegion::Ntsc);

	Reset(false);
}

template<class T> void NesPpu<T>::Reset(bool softReset)
{
	_masterClock = 0;

	//Reset OAM decay timestamps regardless of the reset PPU option
	memset(_oamDecayCycles, 0, sizeof(_oamDecayCycles));
	_enableOamDecay = _console->GetNesConfig().EnableOamDecay;

	if(softReset && _settings->GetNesConfig().DisablePpuReset) {
		//RetroPlug: fast video: the PPU runs on where it was, but the rest of the console's reset (the mapper's) may
		//have changed what it draws: a mid-frame change.
		RpMarkDirty();
		return;
	}

	RpResetFastVideo(); //RetroPlug: fast video

	_preventVblFlag = false;

	_needStateUpdate = false;
	_prevRenderingEnabled = false;
	_renderingEnabled = false;

	_ignoreVramRead = 0;
	_openBus = 0;
	memset(_openBusDecayStamp, 0, sizeof(_openBusDecayStamp));

	_tmpVideoRamAddr = 0;
	_highBitShift = 0;
	_lowBitShift = 0;
	_spriteRamAddr = 0;
	_xScroll = 0;
	_writeToggle = false;

	_control = {};
	_mask = {};
	
	if(!softReset) {
		//"The VBL flag (PPUSTATUS bit 7) is random at power, and unchanged by reset."
		_statusFlags = {};
		_statusFlags.VerticalBlank = _settings->GetNesConfig().RandomizeMapperPowerOnState ? _settings->GetRandomBool() : false;
	}

	_tile = {};
	_currentTilePalette = 0;
	_previousTilePalette = 0;

	_ppuBusAddress = 0;
	_intensifyColorBits = 0;
	_paletteRamMask = 0x3F;
	_lastUpdatedPixel = -1;
	_lastSprite = nullptr;
	_oamCopybuffer = 0;
	_spriteInRange = false;
	_sprite0Added = false;
	_spriteAddrH = 0;
	_spriteAddrL = 0;
	_oamCopyDone = false;

	memset(_hasSprite, 0, sizeof(_hasSprite));
	memset(_spriteTiles, 0, sizeof(_spriteTiles));
	_spriteCount = 0;
	_secondaryOamAddr = 0;
	_sprite0Visible = false;
	_spriteIndex = 0;

	//First execution will be cycle 0, scanline 0
	_scanline = -1;
	_cycle = 340;

	_frameCount = 1;
	_memoryReadBuffer = 0;

	_overflowBugCounter = 0;

	_updateVramAddrDelay = 0;
	_updateVramAddr = 0;

	_firstVisibleSpriteAddr = 0;
	_lastVisibleSpriteAddr = 0;
	
	_allowFullPpuAccess = false;

	UpdateMinimumDrawCycles();
}

template<class T> void NesPpu<T>::UpdateTimings(ConsoleRegion region, bool overclockAllowed)
{
	_region = region;

	switch(_region) {
		case ConsoleRegion::Auto:
			//Should never be Auto
			break;

		case ConsoleRegion::Ntsc:
			_nmiScanline = 241;
			_vblankEnd = 260;
			_standardNmiScanline = 241;
			_standardVblankEnd = 260;
			_masterClockDivider = 4;
			break;
		case ConsoleRegion::Pal:
			_nmiScanline = 241;
			_vblankEnd = 310;
			_standardNmiScanline = 241;
			_standardVblankEnd = 310;
			_masterClockDivider = 5;
			break;
		case ConsoleRegion::Dendy:
			_nmiScanline = 291;
			_vblankEnd = 310;
			_standardNmiScanline = 291;
			_standardVblankEnd = 310;
			_masterClockDivider = 5;
			break;
	}

	if(overclockAllowed) {
		NesConfig& cfg = _console->GetNesConfig();
		_nmiScanline += cfg.PpuExtraScanlinesBeforeNmi;
		_standardVblankEnd += cfg.PpuExtraScanlinesBeforeNmi;
		_vblankEnd += cfg.PpuExtraScanlinesAfterNmi + cfg.PpuExtraScanlinesBeforeNmi;
	}

	_palSpriteEvalScanline = _nmiScanline + 24;
}

template<class T> void NesPpu<T>::UpdateVideoRamAddr()
{
	if(_scanline >= 240 || !IsRenderingEnabled()) {
		_videoRamAddr = (_videoRamAddr + (_control.VerticalWrite ? 32 : 1)) & 0x7FFF;

		//Trigger memory read when setting the vram address - needed by MMC3 IRQ counter
		//"Should be clocked when A12 changes to 1 via $2007 read/write"
		SetBusAddress(_videoRamAddr & 0x3FFF);

		if(!_renderingEnabled) {
			_emu->AddDebugEvent<CpuType::Nes>(DebugEventType::BgColorChange);
		}
	} else {
		//"During rendering (on the pre-render line and the visible lines 0-239, provided either background or sprite rendering is enabled), "
		//it will update v in an odd way, triggering a coarse X increment and a Y increment simultaneously"
		IncHorizontalScrolling();
		IncVerticalScrolling();
	}
}

template<class T> void NesPpu<T>::SetOpenBus(uint8_t mask, uint8_t value)
{
	//Decay expired bits, set new bits and update stamps on each individual bit
	if(mask == 0xFF) {
		//Shortcut when mask is 0xFF - all bits are set to the value and stamps updated
		_openBus = value;
		for(int i = 0; i < 8; i++) {
			_openBusDecayStamp[i] = _frameCount;
		}
	} else {
		uint16_t openBus = (_openBus << 8);
		for(int i = 0; i < 8; i++) {
			openBus >>= 1;
			if(mask & 0x01) {
				if(value & 0x01) {
					openBus |= 0x80;
				} else {
					openBus &= 0xFF7F;
				}
				_openBusDecayStamp[i] = _frameCount;
			} else if(_frameCount - _openBusDecayStamp[i] > 3) {
				//Decay bits to 0 after 3 frames
				//This is a very conservative estimate, individual bits tend to decay
				//much faster than this.
				openBus &= 0xFF7F;
			}
			value >>= 1;
			mask >>= 1;
		}

		_openBus = (uint8_t)openBus;
	}
}

template<class T> uint8_t NesPpu<T>::ApplyOpenBus(uint8_t mask, uint8_t value)
{
	SetOpenBus(~mask, value);
	return value | (_openBus & mask);
}

template<class T> PpuModel NesPpu<T>::GetPpuModel()
{
	if(_mapper->GetGameSystem() == GameSystem::VsSystem) {
		return _mapper->GetPpuModel();
	} else {
		return PpuModel::Ppu2C02;
	}
}

template<class T> void NesPpu<T>::ProcessStatusRegOpenBus(uint8_t &openBusMask, uint8_t &returnValue)
{
	switch(GetPpuModel()) {
		case PpuModel::Ppu2C05A: openBusMask = 0x00; returnValue |= 0x1B; break;
		case PpuModel::Ppu2C05B: openBusMask = 0x00; returnValue |= 0x3D; break;
		case PpuModel::Ppu2C05C: openBusMask = 0x00; returnValue |= 0x1C; break;
		case PpuModel::Ppu2C05D: openBusMask = 0x00; returnValue |= 0x1B; break;
		case PpuModel::Ppu2C05E: openBusMask = 0x00; break;
		default: break;
	}
}

template<class T> uint8_t NesPpu<T>::PeekRam(uint16_t addr)
{
	//Used by debugger to get register values without side-effects (heavily edited copy of ReadRAM)
	uint8_t openBusMask = 0xFF;
	uint8_t returnValue = 0;
	switch(GetRegisterID(addr)) {
		case PpuRegisters::Status:
			returnValue = ((uint8_t)_statusFlags.SpriteOverflow << 5) | ((uint8_t)_statusFlags.Sprite0Hit << 6) | ((uint8_t)_statusFlags.VerticalBlank << 7);
			if(_scanline == _nmiScanline && _cycle < 3) {
				//Clear vertical blank flag
				returnValue &= 0x7F;
			}
			openBusMask = 0x1F;
			ProcessStatusRegOpenBus(openBusMask, returnValue);
			break;

		case PpuRegisters::SpriteData:
			if(!_console->GetNesConfig().DisablePpu2004Reads) {
				if(_scanline <= 239 && IsRenderingEnabled()) {
					if(_cycle >= 257 && _cycle <= 320) {
						uint8_t step = ((_cycle - 257) % 8) > 3 ? 3 : ((_cycle - 257) % 8);
						uint8_t oamAddr = (_cycle - 257) / 8 * 4 + step;
						returnValue = _secondarySpriteRam[oamAddr];
					} else {
						returnValue = _oamCopybuffer;
					}
				} else {
					returnValue = _spriteRam[_spriteRamAddr];
				}
				openBusMask = 0x00;
			}
			break;

		case PpuRegisters::VideoMemoryData:
			returnValue = _memoryReadBuffer;

			if((_videoRamAddr & 0x3FFF) >= 0x3F00 && !_console->GetNesConfig().DisablePaletteRead) {
				returnValue = (ReadPaletteRam(_videoRamAddr) & _paletteRamMask) | (_openBus & 0xC0);
				openBusMask = 0xC0;
			} else {
				openBusMask = 0x00;
			}
			break;

		default:
			break;
	}
	return returnValue | (_openBus & openBusMask);
}

template<class T> uint8_t NesPpu<T>::ReadRam(uint16_t addr)
{
	uint8_t openBusMask = 0xFF;
	uint8_t returnValue = 0;
	switch(GetRegisterID(addr)) {
		case PpuRegisters::Status:
			_writeToggle = false;
			returnValue = (
				((uint8_t)_statusFlags.SpriteOverflow << 5) |
				((uint8_t)_statusFlags.Sprite0Hit << 6) |
				((uint8_t)_statusFlags.VerticalBlank << 7)
			);
			UpdateStatusFlag();
			openBusMask = 0x1F;

			ProcessStatusRegOpenBus(openBusMask, returnValue);
			break;

		case PpuRegisters::SpriteData:
			if(!_console->GetNesConfig().DisablePpu2004Reads) {
				if(_scanline <= 239 && IsRenderingEnabled()) {
					//While the screen is begin drawn
					if(_cycle >= 257 && _cycle <= 320) {
						//If we're doing sprite rendering, set OAM copy buffer to its proper value.  This is done here for performance.
						//It's faster to only do this here when it's needed, rather than splitting LoadSpriteTileInfo() into an 8-step process
						uint8_t step = ((_cycle - 257) % 8) > 3 ? 3 : ((_cycle - 257) % 8);
						_secondaryOamAddr = (_cycle - 257) / 8 * 4 + step;
						_oamCopybuffer = _secondarySpriteRam[_secondaryOamAddr];
					}
					//Return the value that PPU is currently using for sprite evaluation/rendering
					returnValue = _oamCopybuffer;
				} else {
					returnValue = ReadSpriteRam(_spriteRamAddr);
					_emu->ProcessPpuWrite<CpuType::Nes>(_spriteRamAddr, returnValue, MemoryType::NesSpriteRam);
				}
				openBusMask = 0x00;
			}
			break;

		case PpuRegisters::VideoMemoryData:
			if(!_allowFullPpuAccess && _settings->GetNesConfig().RestrictPpuAccessOnFirstFrame) {
				openBusMask = 0x00;
				returnValue = 0;
			} else if(_ignoreVramRead) {
				//2 reads to $2007 in quick succession (2 consecutive CPU cycles) causes the 2nd read to be ignored (normally depends on PPU/CPU timing, but this is the simplest solution)
				//Return open bus in this case? (which will match the last value read)
				openBusMask = 0xFF;
			} else {
				returnValue = _memoryReadBuffer;
				_memoryReadBuffer = ReadVram(_ppuBusAddress & 0x3FFF, MemoryOperationType::Read);

				if((_ppuBusAddress & 0x3FFF) >= 0x3F00 && !_console->GetNesConfig().DisablePaletteRead) {
					//Note: When grayscale is turned on, the read values also have the grayscale mask applied to them
					returnValue = (ReadPaletteRam(_ppuBusAddress) & _paletteRamMask) | (_openBus & 0xC0);
					_emu->ProcessPpuRead<CpuType::Nes>(_ppuBusAddress, returnValue, MemoryType::NesPpuMemory);
					openBusMask = 0xC0;
				} else {
					openBusMask = 0x00;
				}

				if(_scanline < 240 && IsRenderingEnabled()) {
					_emu->BreakIfDebugging(CpuType::Nes, BreakSource::NesInvalidVramAccess);
				}

				_ignoreVramRead = 6;
				_needStateUpdate = true;
				_needVideoRamIncrement = true;
			}
			break;

		default:
			break;
	}
	return ApplyOpenBus(openBusMask, returnValue);
}

//RetroPlug: fast video: plan the frame at the start of its pre-render line, where its picture begins. With fast video
//off (or the Mesen debugger attached, so breakpoints, traces and the event viewer see the stock PPU) every frame is
//full and the bookkeeping below is not kept, so the first fast frame after it is a full one. Otherwise a frame is full
//when anything it is drawn from changed since the last drawn frame (the signature, OAM, a dirty mark) or 60 frames
//have passed since the last full one; else it is lite. A frame whose only changes are nametable rows (RpNoteVramWrite)
//or sprites is partial: it draws the lines showing them, over the last picture.
template<class T> void NesPpu<T>::RpPlanFrame()
{
	_rpFast = RpFastVideoOn();
	_rpLiteLine = false;
	_rpNoDraw = false;
	if(!_rpFast) {
		_rpFrameKind = RpFrame::Full;
		_rpDirty = true;
		_mapper->SetPpuLiteBusy(false);
	} else {
		const uint8_t sig[6] = {
			(uint8_t)_tmpVideoRamAddr, (uint8_t)(_tmpVideoRamAddr >> 8), _xScroll, _rpCtrlRaw, _rpMaskRaw, _spriteRamAddr
		};
		const bool sameSig = memcmp(sig, _rpLastSig, sizeof(sig)) == 0;
		const bool oamChanged = memcmp(_spriteRam, _rpLastOam, sizeof(_rpLastOam)) != 0;
		//A coarse Y of 30 or 31 scrolls into the attribute bytes, where screen line y no longer shows nametable row
		//(scroll + y) / 8, so a row change there is planned as a full frame.
		const bool scrollInAttributes = ((_tmpVideoRamAddr >> 5) & 0x1F) >= 30;
		//A partial frame starts from the last published picture, so without one it is full.
		if(!sameSig || _rpDirty || _rpFramesSinceFull >= 60 || (_rpAnyRowDirty && scrollInAttributes) || !_rpLastPublished) {
			_rpFrameKind = RpFrame::Full;
		} else if(_rpAnyRowDirty || oamChanged) {
			_rpFrameKind = RpFrame::Partial;
			memset(_rpLineFull, 0, sizeof(_rpLineFull));
			bool need[240] = {};
			//A sprite that changed reaches the lines it covered and the lines it covers now, which includes every line
			//where it changes which eight sprites win.
			if(oamChanged) {
				const uint32_t height = _control.LargeSprites ? 16 : 8;
				for(uint32_t i = 0; i < 64; i++) {
					const uint8_t* now = &_spriteRam[i * 4];
					const uint8_t* was = &_rpLastOam[i * 4];
					if(memcmp(now, was, 4) == 0) {
						continue;
					}
					for(const uint8_t* sprite : { now, was }) {
						for(uint32_t y = (uint32_t)sprite[0] + 1; y <= (uint32_t)sprite[0] + height && y < 240; y++) {
							need[y] = true;
						}
					}
				}
			}
			//Screen line y shows nametable row ((coarse Y * 8 + fine Y + y) mod 240) / 8: v starts the frame as t, and a
			//scroll write while the frame is drawn makes it draw every later line anyway (WriteRam).
			const uint32_t y0 = ((_tmpVideoRamAddr >> 5) & 0x1F) * 8 + ((_tmpVideoRamAddr >> 12) & 0x07);
			for(uint32_t y = 0; y < 240; y++) {
				if(_rpRowDirty[((y0 + y) % 240) >> 3]) {
					need[y] = true;
				}
			}
			//A drawn line needs the line before it as a prep line at least.
			for(uint32_t y = 0; y < 240; y++) {
				if(need[y]) {
					_rpLineFull[y + 1] = 2;
					if(_rpLineFull[y] == 0) {
						_rpLineFull[y] = 1;
					}
				}
			}
		} else {
			_rpFrameKind = RpFrame::Lite;
		}
		if(_rpFrameKind != RpFrame::Lite) {
			memcpy(_rpLastSig, sig, sizeof(sig));
			memcpy(_rpLastOam, _spriteRam, sizeof(_rpLastOam));
			_rpDirty = false;
			memset(_rpRowDirty, 0, sizeof(_rpRowDirty));
			_rpAnyRowDirty = false;
		}
	}
	_rpFramesSinceFull = _rpFrameKind == RpFrame::Full ? 0 : _rpFramesSinceFull + 1;
	_rpFrameCounts[(int)_rpFrameKind]++;
}

//RetroPlug: fast video: the test each frame's plan makes. Only the default PPU: an HD pack's PPU (and its builder)
//records per-pixel tile data a lite frame would not, and the NSF player's draws nothing. A VS system (mapper 99) never
//gets here with fast video on: it is off MesenNesSystem::fastVideoMapperAllowed's list.
template<class T> bool NesPpu<T>::RpFastVideoOn()
{
	return std::is_same<T, DefaultNesPpu>::value && _settings->GetNesConfig().RpFastVideo && !_emu->IsDebugging();
}

//RetroPlug: fast video: the line's mode, from the frame's plan, at its dot 0. Lines from 240 on draw nothing in any
//frame, so they are event-only too (Run steps their dots), except where a PAL PPU refreshes OAM (Exec, from
//_palSpriteEvalScanline on), which runs every dot.
template<class T> void NesPpu<T>::RpPlanLine()
{
	const bool visible = _scanline < 240;
	const bool palOamRefresh = _region == ConsoleRegion::Pal && _scanline >= (int32_t)_palSpriteEvalScanline;
	_rpLiteLine = visible
		? _rpFrameKind == RpFrame::Lite || (_rpFrameKind == RpFrame::Partial && _rpLineFull[_scanline + 1] == 0)
		: !palOamRefresh;
	_rpNoDraw = visible && _scanline >= 0 && _rpFrameKind == RpFrame::Partial && _rpLineFull[_scanline + 1] == 1;
	_rpLineStartedLite = _rpLiteLine;
	_rpConvertedAt = 0;
}

//RetroPlug: fast video: a reset or a loaded state leaves nothing the plan knew true: the rest of this frame is the
//stock PPU and the next is drawn in full. A lite frame in progress first moves to a buffer of its own seeded with the
//last picture (RpSeedDrawBuffer), as RpMidFrame does, so the lines it has passed show that picture.
template<class T> void NesPpu<T>::RpResetFastVideo()
{
	//In vblank (line 240 on) the lite frame was already sent and its buffer is the published picture, all of whose
	//lines it shows: nothing is drawn into it before the next frame swaps buffers, so there is nothing to seed.
	if(_rpFrameKind == RpFrame::Lite && _scanline < 240) {
		RpSeedDrawBuffer();
	}
	_rpDirty = true;
	_rpFrameKind = RpFrame::Full;
	_rpLiteLine = false;
	_rpNoDraw = false;
	_mapper->SetPpuLiteBusy(false);
}

//RetroPlug: fast video: a lite frame runs in the last published picture's own buffer (ProcessScanlineFirstCycle),
//which already holds every line of it. Before such a frame draws anything it moves to the other buffer, seeded with
//that picture, so the published one stays the previous buffer, as on the stock PPU.
template<class T> void NesPpu<T>::RpSeedDrawBuffer()
{
	if(_rpLastPublished && _currentOutputBuffer == _rpLastPublished) {
		uint16_t* other = (_currentOutputBuffer == _outputBuffers[0]) ? _outputBuffers[1] : _outputBuffers[0];
		memcpy(other, _rpLastPublished, NesConstants::ScreenPixelCount * sizeof(uint16_t));
		_currentOutputBuffer = other;
	}
}

//RetroPlug: fast video: a $2007 write outside the lines being drawn changes the picture only if it changes a byte, and
//only the lines it can reach.
template<class T> void NesPpu<T>::RpNoteVramWrite(uint8_t value)
{
	const uint16_t a = _ppuBusAddress & 0x3FFF;
	const uint8_t before = a >= 0x3F00 ? ReadPaletteRam(a) : _mapper->DebugReadVram(a, true);
	const uint8_t after = a >= 0x3F00 ? (uint8_t)(value & 0x3F) : value;
	if(before == after) {
		return;
	}
	if(a >= 0x2000 && a < 0x3F00 && !_mapper->RpNametableWriteReachesOtherRows(a)) {
		//A nametable byte reaches the one tile row showing it, an attribute byte the four rows its 32x32 area covers, in
		//whichever nametable: all four map onto the same rows.
		const uint16_t offset = a & 0x3FF;
		if(offset < 0x3C0) {
			_rpRowDirty[offset >> 5] = true;
		} else {
			const uint32_t attributeRow = (offset - 0x3C0) >> 3;
			for(uint32_t row = attributeRow * 4; row < attributeRow * 4 + 4 && row < 30; row++) {
				_rpRowDirty[row] = true;
			}
		}
		_rpAnyRowDirty = true;
		//A $2007 write reaches here only on vblank's lines (any write on lines -1..239 marks the frame dirty instead,
		//see WriteRam), so the row is the next frame's to draw: RpPlanFrame draws every line showing it, and the line
		//before each as a prep line.
	} else {
		//Palette RAM, pattern memory (CHR-RAM) and a nametable the mapper also draws elsewhere reach every line.
		RpMarkDirty();
	}
}

//RetroPlug: fast video: a picture-affecting change while lines -1..239 run. A lite frame becomes a partial one seeded
//with the last picture (it was never going to be drawn, so its buffer does not hold it), and every line after the
//change is drawn. The line in progress, if it was event-only, runs in full from here without pixels: its own pixels up
//to here are the last picture's, and the rest cannot be drawn, its tiles having been fetched event-only, so it shows
//the last picture for this frame (the next one is full: RpMarkDirty). Its sprite evaluation, which picks the NEXT
//line's sprites over dots 1-256, reads only OAM, so it is replayed up to this dot while rendering is on. From dot 257
//on the line also fetched the next line's sprites (257-320) and first two tiles (321-336) event-only, so after that
//point (at any point, on a mapper that counts fetches) the next line is a prep line too and drawing resumes after it.
template<class T> void NesPpu<T>::RpMidFrame()
{
	if(!_rpFast || _rpFrameKind == RpFrame::Full || _scanline >= 239) {
		//Line 239 has no later line to draw, but if it runs event-only the rest of it runs stock without pixels (it
		//shows the last picture), so a change such as rendering turned off reaches what the mapper sees on the stock dot.
		if(_rpLiteLine && _scanline < 240) {
			_rpLiteLine = false;
			_rpNoDraw = true;
			_mapper->SetPpuLiteBusy(false);
		}
		return;
	}
	if(_rpFrameKind == RpFrame::Lite) {
		RpSeedDrawBuffer();
		memset(_rpLineFull, 0, sizeof(_rpLineFull));
		_rpFrameCounts[(int)RpFrame::Lite]--;
		_rpConversions++;
		_rpFrameKind = RpFrame::Partial;
	}
	const int line = _scanline + 1; //_rpLineFull's index of the line in progress
	if(_rpLiteLine) {
		_rpLiteLine = false;
		_rpConvertedAt = (uint16_t)_cycle;
		if(_rpLineFull[line] == 0) {
			_rpLineFull[line] = 1;
		}
		if(_scanline >= 0 && _cycle >= 1 && _cycle <= 256) {
			RpCatchUpSpriteEvaluation();
		}
	}
	//A mapper that counts the PPU's nametable fetches to pick banks within a line (MMC5: the 8x16 sprite banks and the
	//vertical split, from _splitTileNumber) saw too few of them on the event-only part of this line, so the rest of it
	//fetches the next line's sprites and first tiles from the wrong banks: for such a mapper every conversion is late.
	//So is one that turns rendering on at dots 65-256 with it off: the replay above did nothing
	//(ProcessSpriteEvaluation returns at once with rendering off), so the full run resumes from this core's evaluation
	//state, whose last evaluated line can be a frame behind the stock PPU's (it evaluated every line of the lite frames
	//this core skipped), and the next line's sprites would not be the stock ones. The pre-render line is not this case:
	//neither core evaluates sprites on it, and line 0 is the prep line below, whose evaluation starts from a full reset
	//at dot 65.
	const bool late = _rpLineStartedLite && (_mapper->RpCountsPpuFetches() ||
		(_scanline >= 0 && !IsRenderingEnabled() && _cycle >= 65) ||
		_rpConvertedAt >= (_scanline >= 0 ? 257 : 321));
	if(late && _rpLineFull[line + 1] == 0) {
		_rpLineFull[line + 1] = 1;
	}
	for(int y = _scanline + (late ? 2 : 1); y < 240; y++) {
		_rpLineFull[y + 1] = 2;
	}
	_rpNoDraw = _scanline >= 0 && _rpLineFull[line] == 1;
	_mapper->SetPpuLiteBusy(false);
}

//RetroPlug: fast video: the sprite evaluation an event-only line skipped, dots 1 to the current one, run now. It reads
//OAM and writes the secondary OAM and its own counters, nothing the mapper or VRAM sees.
template<class T> void NesPpu<T>::RpCatchUpSpriteEvaluation()
{
	const uint32_t now = _cycle;
	for(uint32_t c = 1; c <= now; c++) {
		_cycle = c;
		ProcessSpriteEvaluation();
	}
	_cycle = now;
}

template<class T> void NesPpu<T>::WriteRam(uint16_t addr, uint8_t value)
{
	//RetroPlug: fast video: the raw $2000/$2001 values are part of a frame's signature (RpPlanFrame). With fast video
	//on, any PPU register write while lines -1..239 run (with rendering off a visible pixel is the backdrop, or the
	//palette entry the VRAM address points at; with it on, a raster effect or a late update) can change what the rest of
	//the frame shows, which a frame-start plan cannot see: every later line is drawn, and the next frame in full. A $2007
	//write is compared with what it overwrites instead, so a write that changes no byte moves nothing.
	const PpuRegisters rpReg = GetRegisterID(addr);
	if(rpReg == PpuRegisters::Control) {
		_rpCtrlRaw = value;
	} else if(rpReg == PpuRegisters::Mask) {
		_rpMaskRaw = value;
	}
	if(_rpFast) {
		if(_scanline < 240 && rpReg != PpuRegisters::Status) {
			RpMarkDirty();
		} else if(rpReg == PpuRegisters::VideoMemoryData) {
			RpNoteVramWrite(value);
		}
	}
	if(addr != 0x4014) {
		SetOpenBus(0xFF, value);
	}

	switch(GetRegisterID(addr)) {
		case PpuRegisters::Control:
			if(GetPpuModel() >= PpuModel::Ppu2C05A && GetPpuModel() <= PpuModel::Ppu2C05E) {
				SetMaskRegister(value);
			} else {
				SetControlRegister(value);
			}
			break;

		case PpuRegisters::Mask:
			if(GetPpuModel() >= PpuModel::Ppu2C05A && GetPpuModel() <= PpuModel::Ppu2C05E) {
				SetControlRegister(value);
			} else {
				SetMaskRegister(value);
			}
			break;

		case PpuRegisters::SpriteAddr:
			_spriteRamAddr = value;
			break;

		case PpuRegisters::SpriteData:
			if((_scanline >= 240 && (_region != ConsoleRegion::Pal || _scanline < _palSpriteEvalScanline)) || !IsRenderingEnabled()) {
				if((_spriteRamAddr & 0x03) == 0x02) {
					//"The three unimplemented bits of each sprite's byte 2 do not exist in the PPU and always read back as 0 on PPU revisions that allow reading PPU OAM through OAMDATA ($2004)"
					value &= 0xE3;
				}
				WriteSpriteRam(_spriteRamAddr, value);
				_emu->ProcessPpuWrite<CpuType::Nes>(_spriteRamAddr, value, MemoryType::NesSpriteRam);
				_spriteRamAddr = (_spriteRamAddr + 1) & 0xFF;
			} else {
				//"Writes to OAMDATA during rendering (on the pre-render line and the visible lines 0-239, provided either sprite or background rendering is enabled) do not modify values in OAM, 
				//but do perform a glitchy increment of OAMADDR, bumping only the high 6 bits"
				_spriteRamAddr = (_spriteRamAddr + 4) & 0xFF;
				_emu->BreakIfDebugging(CpuType::Nes, BreakSource::NesInvalidOamWrite);
			}
			break;

		case PpuRegisters::ScrollOffsets:
			if(!_allowFullPpuAccess && _settings->GetNesConfig().RestrictPpuAccessOnFirstFrame) {
				return;
			}

			if(_writeToggle) {
				_tmpVideoRamAddr = (_tmpVideoRamAddr & ~0x73E0) | ((value & 0xF8) << 2) | ((value & 0x07) << 12);
			} else {
				_xScroll = value & 0x07;

				uint16_t newAddr = (_tmpVideoRamAddr & ~0x001F) | (value >> 3);
				ProcessTmpAddrScrollGlitch(newAddr, _console->GetMemoryManager()->GetOpenBus() >> 3, 0x001F);
			}
			_writeToggle = !_writeToggle;
			break;

		case PpuRegisters::VideoMemoryAddr:
			if(!_allowFullPpuAccess && _settings->GetNesConfig().RestrictPpuAccessOnFirstFrame) {
				return;
			}

			if(_writeToggle) {
				_tmpVideoRamAddr = (_tmpVideoRamAddr & ~0x00FF) | value;

				//Video RAM update is apparently delayed by 3 PPU cycles (based on Visual NES findings)
				_needStateUpdate = true;
				_updateVramAddrDelay = 3;
				_updateVramAddr = _tmpVideoRamAddr;
			} else {
				uint16_t newAddr = (_tmpVideoRamAddr & ~0xFF00) | ((value & 0x3F) << 8);
				ProcessTmpAddrScrollGlitch(newAddr, _console->GetMemoryManager()->GetOpenBus() << 8, 0x0C00);
			}
			_writeToggle = !_writeToggle;
			break;

		case PpuRegisters::VideoMemoryData:
			if((_ppuBusAddress & 0x3FFF) >= 0x3F00) {
				WritePaletteRam(_ppuBusAddress, value);
				_emu->ProcessPpuWrite<CpuType::Nes>(_ppuBusAddress, value, MemoryType::NesPpuMemory);
			} else {
				if(_scanline >= 240 || !IsRenderingEnabled()) {
					_mapper->WriteVram(_ppuBusAddress & 0x3FFF, value);
				} else {
					//During rendering, the value written is ignored, and instead the address' LSB is used (not confirmed, based on Visual NES)
					_mapper->WriteVram(_ppuBusAddress & 0x3FFF, _ppuBusAddress & 0xFF);
					_emu->BreakIfDebugging(CpuType::Nes, BreakSource::NesInvalidVramAccess);
				}
			}
			_needStateUpdate = true;
			_needVideoRamIncrement = true;
			break;

		case PpuRegisters::SpriteDMA:
			_console->GetCpu()->RunDMATransfer(value);
			break;

		default:
			break;
	}

	//RetroPlug: fast video: the stock PPU zeroes OAMADDR on every dot 257-320 of a rendering line, a lite line only at
	//257 (Run steps over the rest). A $2003 / $2004 write (OAM DMA's included) landing after 257 would keep its value on
	//a lite line where the stock one is zeroed at the next dot, and a later $2004 access or DMA would use it: zero it
	//now.
	if(_rpLiteLine && _scanline < 240 && _cycle >= 257 && _cycle < 320 && IsRenderingEnabled()) {
		_spriteRamAddr = 0;
	}
}

template<class T> void NesPpu<T>::ProcessTmpAddrScrollGlitch(uint16_t normalAddr, uint16_t value, uint16_t mask)
{
	_tmpVideoRamAddr = normalAddr;
	if(_cycle == 257 && _console->GetNesConfig().EnablePpu2000ScrollGlitch && _scanline < 240 && IsRenderingEnabled()) {
		//Use open bus to set some parts of V (glitch that occurs when writing to $2000/$2005/$2006 on cycle 257)
		_videoRamAddr = (_videoRamAddr & ~mask) | (value & mask);
		_emu->BreakIfDebugging(CpuType::Nes, BreakSource::NesBreakOnPpuScrollGlitch);
	}
}

template<class T> void NesPpu<T>::SetControlRegister(uint8_t value)
{
	if(!_allowFullPpuAccess && _settings->GetNesConfig().RestrictPpuAccessOnFirstFrame) {
		return;
	}

	uint8_t nameTable = (value & 0x03);

	uint16_t normalAddr = (_tmpVideoRamAddr & ~0x0C00) | (nameTable << 10);
	ProcessTmpAddrScrollGlitch(normalAddr, _console->GetMemoryManager()->GetOpenBus() << 10, 0x0400);
	
	_control.VerticalWrite = (value & 0x04) == 0x04;
	_control.SpritePatternAddr = ((value & 0x08) == 0x08) ? 0x1000 : 0x0000;
	_control.BackgroundPatternAddr = ((value & 0x10) == 0x10) ? 0x1000 : 0x0000;
	_control.LargeSprites = (value & 0x20) == 0x20;

	_control.SecondaryPpu = (value & 0x40) == 0x40;
	if(_control.SecondaryPpu) {
		_emu->BreakIfDebugging(CpuType::Nes, BreakSource::NesBreakOnExtOutputMode);
	}
	_control.NmiOnVerticalBlank = (value & 0x80) == 0x80;
	
	//"By toggling NMI_output ($2000 bit 7) during vertical blank without reading $2002, a program can cause /NMI to be pulled low multiple times, causing multiple NMIs to be generated."
	if(!_control.NmiOnVerticalBlank) {
		_console->GetCpu()->ClearNmiFlag();
	} else if(_control.NmiOnVerticalBlank && _statusFlags.VerticalBlank) {
		_console->GetCpu()->SetNmiFlag();
	}
}

template<class T> void NesPpu<T>::SetMaskRegister(uint8_t value)
{
	if(!_allowFullPpuAccess && _settings->GetNesConfig().RestrictPpuAccessOnFirstFrame) {
		return;
	}

	_mask.Grayscale = (value & 0x01) == 0x01;
	_mask.BackgroundMask = (value & 0x02) == 0x02;
	_mask.SpriteMask = (value & 0x04) == 0x04;
	_mask.BackgroundEnabled = (value & 0x08) == 0x08;
	_mask.SpritesEnabled = (value & 0x10) == 0x10;
	_mask.IntensifyBlue = (value & 0x80) == 0x80;

	if(_region == ConsoleRegion::Ntsc) {
		_mask.IntensifyRed = (value & 0x20) == 0x20;
		_mask.IntensifyGreen = (value & 0x40) == 0x40;
	} else if(_region == ConsoleRegion::Pal || _region == ConsoleRegion::Dendy) {
		//"Note that on the Dendy and PAL NES, the green and red bits swap meaning."
		_mask.IntensifyRed = (value & 0x40) == 0x40;
		_mask.IntensifyGreen = (value & 0x20) == 0x20;
	}

	if(_renderingEnabled != (_mask.BackgroundEnabled | _mask.SpritesEnabled)) {
		_needStateUpdate = true;
	}

	UpdateMinimumDrawCycles();
	UpdateGrayscaleAndIntensifyBits();

	_emu->AddDebugEvent<CpuType::Nes>(DebugEventType::BgColorChange);
}

template<class T> void NesPpu<T>::UpdateStatusFlag()
{
	_statusFlags.VerticalBlank = false;
	_console->GetCpu()->ClearNmiFlag();

	if(_scanline == _nmiScanline && _cycle == 0) {
		//"Reading one PPU clock before reads it as clear and never sets the flag or generates NMI for that frame."
		_preventVblFlag = true;
	}
}

//Taken from http://wiki.nesdev.com/w/index.php/The_skinny_on_NES_scrolling#Wrapping_around
template<class T> void NesPpu<T>::IncVerticalScrolling()
{
	uint16_t addr = _videoRamAddr;

	if((addr & 0x7000) != 0x7000) {
		// if fine Y < 7
		addr += 0x1000;                    // increment fine Y
	} else {
		// fine Y = 0
		addr &= ~0x7000;
		int y = (addr & 0x03E0) >> 5;	// let y = coarse Y
		if(y == 29) {
			y = 0;                  // coarse Y = 0
			addr ^= 0x0800;                  // switch vertical nametable
		} else if(y == 31){
			y = 0;              // coarse Y = 0, nametable not switched
		} else {
			y++;                  // increment coarse Y
		}
		addr = (addr & ~0x03E0) | (y << 5);     // put coarse Y back into v
	}
	_videoRamAddr = addr;
}

//Taken from http://wiki.nesdev.com/w/index.php/The_skinny_on_NES_scrolling#Wrapping_around
template<class T> void NesPpu<T>::IncHorizontalScrolling()
{
	//Increase coarse X scrolling value.
	uint16_t addr = _videoRamAddr;
	if((addr & 0x001F) == 31) {
		//When the value is 31, wrap around to 0 and switch nametable
		addr = (addr & ~0x001F) ^ 0x0400;
	} else {
		addr++;
	}
	_videoRamAddr = addr;
}

//Taken from http://wiki.nesdev.com/w/index.php/The_skinny_on_NES_scrolling#Tile_and_attribute_fetching
template<class T> uint16_t NesPpu<T>::GetNameTableAddr()
{
	return 0x2000 | (_videoRamAddr & 0x0FFF);
}

//Taken from http://wiki.nesdev.com/w/index.php/The_skinny_on_NES_scrolling#Tile_and_attribute_fetching
template<class T> uint16_t NesPpu<T>::GetAttributeAddr()
{
	return 0x23C0 | (_videoRamAddr & 0x0C00) | ((_videoRamAddr >> 4) & 0x38) | ((_videoRamAddr >> 2) & 0x07);
}

template<class T> void NesPpu<T>::SetBusAddress(uint16_t addr)
{
	_ppuBusAddress = addr;
	if(_mapper->HasVramAddressHook()) {
		_mapper->NotifyVramAddressChange(addr);
	}
}

template<class T> uint8_t NesPpu<T>::ReadVram(uint16_t addr, MemoryOperationType type)
{
	SetBusAddress(addr);
	return _mapper->ReadVram(addr, type);
}

template<class T> void NesPpu<T>::WriteVram(uint16_t addr, uint8_t value)
{
	SetBusAddress(addr);
	_mapper->WriteVram(addr, value);
}

template<class T> void NesPpu<T>::LoadTileInfo()
{
	if(IsRenderingEnabled()) {
		switch(_cycle & 0x07) {
			case 1: {
				((T*)this)->StoreTileInformation(); //Used by HD packs

				_previousTilePalette = _currentTilePalette;
				_currentTilePalette = _tile.PaletteOffset;

				_lowBitShift |= _tile.LowByte;
				_highBitShift |= _tile.HighByte;

				uint8_t tileIndex = ReadVram(GetNameTableAddr());
				_tile.TileAddr = (tileIndex << 4) | (_videoRamAddr >> 12) | _control.BackgroundPatternAddr;
				break;
			}

			case 3: {
				uint8_t shift = ((_videoRamAddr >> 4) & 0x04) | (_videoRamAddr & 0x02);
				_tile.PaletteOffset = ((ReadVram(GetAttributeAddr()) >> shift) & 0x03) << 2;
				break;
			}

			case 5:
				_tile.LowByte = ReadVram(_tile.TileAddr);
				break;

			case 7:
				_tile.HighByte = ReadVram(_tile.TileAddr + 8);
				break;
		}
	}
}

template<class T> void NesPpu<T>::LoadSprite(uint8_t spriteY, uint8_t tileIndex, uint8_t attributes, uint8_t spriteX, bool extraSprite)
{
	bool backgroundPriority = (attributes & 0x20) == 0x20;
	bool horizontalMirror = (attributes & 0x40) == 0x40;
	bool verticalMirror = (attributes & 0x80) == 0x80;

	uint16_t tileAddr;
	uint8_t lineOffset;
	if(verticalMirror) {
		lineOffset = (_control.LargeSprites ? 15 : 7) - (_scanline - spriteY);
	} else {
		lineOffset = _scanline - spriteY;
	}

	if(_control.LargeSprites) {
		tileAddr = (((tileIndex & 0x01) ? 0x1000 : 0x0000) | ((tileIndex & ~0x01) << 4)) + (lineOffset >= 8 ? lineOffset + 8 : lineOffset);
	} else {
		tileAddr = ((tileIndex << 4) | _control.SpritePatternAddr) + lineOffset;
	}

	bool fetchLastSprite = true;
	if((_spriteIndex < _spriteCount || extraSprite) && spriteY < 240) {
		NesSpriteInfo &info = _spriteTiles[_spriteIndex];
		info.BackgroundPriority = backgroundPriority;
		info.HorizontalMirror = horizontalMirror;
		info.PaletteOffset = ((attributes & 0x03) << 2) | 0x10;
		if(extraSprite) {
			//Use DebugReadVram for extra sprites to prevent side-effects.
			info.LowByte = _mapper->DebugReadVram(tileAddr);
			info.HighByte = _mapper->DebugReadVram(tileAddr + 8);
		} else {
			fetchLastSprite = false;
			info.LowByte = ReadVram(tileAddr);
			info.HighByte = ReadVram(tileAddr + 8);
		}
		info.SpriteX = spriteX;
		((T*)this)->StoreSpriteInformation(verticalMirror, tileAddr, lineOffset); //Used by HD packs

		if(_scanline >= 0) {
			//Sprites read on prerender scanline are not shown on scanline 0
			for(int i = 0; i < 8 && spriteX + i + 1 < 257; i++) {
				_hasSprite[spriteX + i + 1] = true;
			}
		}
	}

	if(fetchLastSprite) {
		//Fetches to sprite 0xFF for remaining sprites/hidden - used by MMC3 IRQ counter
		lineOffset = 0;
		tileIndex = 0xFF;
		if(_control.LargeSprites) {
			tileAddr = (((tileIndex & 0x01) ? 0x1000 : 0x0000) | ((tileIndex & ~0x01) << 4)) + (lineOffset >= 8 ? lineOffset + 8 : lineOffset);
		} else {
			tileAddr = ((tileIndex << 4) | _control.SpritePatternAddr) + lineOffset;
		}

		ReadVram(tileAddr);
		ReadVram(tileAddr + 8);
	}

	_spriteIndex++;
}

template<class T> void NesPpu<T>::LoadExtraSprites()
{
	if(_spriteCount == 8 && ((T*)this)->RemoveSpriteLimit()) {
		bool loadExtraSprites = true;
		
		if(((T*)this)->UseAdaptiveSpriteLimit()) {
			uint16_t lastPosition = 0xFFFF;
			uint8_t identicalSpriteCount = 0;
			uint8_t maxIdenticalSpriteCount = 0;
			for(int i = 0; i < 64; i++) {
				uint8_t y = _spriteRam[i << 2];
				if(_scanline >= y && _scanline < y + (_control.LargeSprites ? 16 : 8)) {
					uint8_t x = _spriteRam[(i << 2) + 3];
					uint16_t position = (y << 8) | x;
					if(lastPosition != position) {
						if(identicalSpriteCount > maxIdenticalSpriteCount) {
							maxIdenticalSpriteCount = identicalSpriteCount;
						}
						lastPosition = position;
						identicalSpriteCount = 1;
					} else {
						identicalSpriteCount++;
					}
				}
			}
			loadExtraSprites = identicalSpriteCount < 8 && maxIdenticalSpriteCount < 8;
		}

		if(loadExtraSprites) {
			for(uint32_t i = (_lastVisibleSpriteAddr + 4) & 0xFC; i != (uint32_t)(_firstVisibleSpriteAddr & 0xFC); i = (i + 4) & 0xFC) {
				uint8_t spriteY = _spriteRam[i];
				if(_scanline >= spriteY && _scanline < spriteY + (_control.LargeSprites ? 16 : 8)) {
					LoadSprite(spriteY, _spriteRam[i + 1], _spriteRam[i + 2], _spriteRam[i + 3], true);
					_spriteCount++;
				}
			}
		}
	}
}

template<class T> void NesPpu<T>::LoadSpriteTileInfo()
{
	uint8_t *spriteAddr = _secondarySpriteRam + _spriteIndex * 4;
	LoadSprite(*spriteAddr, *(spriteAddr+1), *(spriteAddr+2), *(spriteAddr+3), false);
}

template<class T> void NesPpu<T>::ShiftTileRegisters()
{
	_lowBitShift <<= 1;
	_highBitShift <<= 1;
}

template<class T> uint8_t NesPpu<T>::GetPixelColor()
{
	uint8_t offset = _xScroll;
	uint8_t backgroundColor = 0;
	uint8_t spriteBgColor = 0;

	if(_cycle > _minimumDrawBgCycle) {
		//BackgroundMask = false: Hide background in leftmost 8 pixels of screen
		spriteBgColor = (((_lowBitShift << offset) & 0x8000) >> 15) | (((_highBitShift << offset) & 0x8000) >> 14);
		if(_emulatorBgEnabled) {
			backgroundColor = spriteBgColor;
		}
	}

	if(_hasSprite[_cycle] && _cycle > _minimumDrawSpriteCycle) {
		//SpriteMask = true: Hide sprites in leftmost 8 pixels of screen
		for(uint8_t i = 0; i < _spriteCount; i++) {
			int32_t shift = (int32_t)_cycle - _spriteTiles[i].SpriteX - 1;
			if(shift >= 0 && shift < 8) {
				_lastSprite = &_spriteTiles[i];
				uint8_t spriteColor;
				if(_spriteTiles[i].HorizontalMirror) {
					spriteColor = ((_lastSprite->LowByte >> shift) & 0x01) | ((_lastSprite->HighByte >> shift) & 0x01) << 1;
				} else {
					spriteColor = ((_lastSprite->LowByte << shift) & 0x80) >> 7 | ((_lastSprite->HighByte << shift) & 0x80) >> 6;
				}

				if(spriteColor != 0) {
					//First sprite without a 00 color, use it.
					if(i == 0 && spriteBgColor != 0 && _sprite0Visible && _cycle != 256 && _mask.BackgroundEnabled && !_statusFlags.Sprite0Hit && _cycle > _minimumDrawSpriteStandardCycle) {
						//"The hit condition is basically sprite zero is in range AND the first sprite output unit is outputting a non-zero pixel AND the background drawing unit is outputting a non-zero pixel."
						//"Sprite zero hits do not register at x=255" (cycle 256)
						//"... provided that background and sprite rendering are both enabled"
						//"Should always miss when Y >= 239"
						_statusFlags.Sprite0Hit = true;

						_emu->AddDebugEvent<CpuType::Nes>(DebugEventType::SpriteZeroHit);
					}

					if(_emulatorSpritesEnabled && (backgroundColor == 0 || !_spriteTiles[i].BackgroundPriority)) {
						//Check sprite priority
						return _lastSprite->PaletteOffset + spriteColor;
					}
					break;
				}
			}
		}
	}
	return ((offset + ((_cycle - 1) & 0x07) < 8) ? _previousTilePalette : _currentTilePalette) + backgroundColor;
}

template<class T> void NesPpu<T>::ProcessScanlineImpl()
{
	//Only called for cycle 1+
	//RetroPlug: fast video: an event-only line keeps what the CPU and the mapper observe without pixels: the nametable
	//fetches at dots 1, 9, 337 and 339 and the attribute fetch at 3 (MMC5 detects a scanline from three identical
	//nametable reads then the attribute read, and is in frame from the next nametable fetch), the scroll increments and
	//copies, the pre-render line's vblank clear and its OAMADDR copy, OAMADDR's reset at 257, and the odd-frame skip. No
	//pattern or attribute data, no pixels, no sprite evaluation or sprite fetches. It all happens on a handful of dots,
	//which Run steps between; of the 32 horizontal increments the first is made at 8, for the fetch at 9, and the other
	//31 together at 256, as nothing reads v between the fetches kept here.
	if(_rpLiteLine) {
		const bool rendering = IsRenderingEnabled();
		switch(_cycle) {
			case 1:
				if(_scanline < 0) {
					_statusFlags.VerticalBlank = false;
					_console->GetCpu()->ClearNmiFlag();
					//The pre-render line's OAMADDR copy (dots 1-8 of the stock PPU) at once: nothing touches OAM in
					//between.
					if(_spriteRamAddr >= 0x08 && rendering && !_settings->GetNesConfig().DisableOamAddrBug) {
						for(uint8_t i = 0; i < 8; i++) {
							WriteSpriteRam(i, ReadSpriteRam((_spriteRamAddr & 0xF8) + i));
						}
					}
				}
				if(rendering) {
					uint8_t tileIndex = ReadVram(GetNameTableAddr());
					_tile.TileAddr = (tileIndex << 4) | (_videoRamAddr >> 12) | _control.BackgroundPatternAddr;
				}
				break;
			case 3:
				if(rendering) {
					ReadVram(GetAttributeAddr());
					//A mapper that tells rendering from idle by PPU reads (MMC5: no read for 3 CPU cycles drops its
					//in-frame flag) is told the line is rendering from here to 337, the stretch where the stock PPU
					//reads every 2 dots and this line reads nothing. Outside it the reads kept here are close enough to
					//keep it alive themselves, so the flag drops exactly where the stock one does.
					_mapper->SetPpuLiteBusy(true);
				}
				break;
			case 8:
				if(_prevRenderingEnabled) {
					IncHorizontalScrolling();
				}
				break;
			case 9:
				//The line's second nametable fetch, where MMC5 turns its in-frame flag on after the line start it
				//detected at dot 3 (the CPU sees it in $5204 and in what an ExRAM write stores).
				if(rendering) {
					uint8_t tileIndex = ReadVram(GetNameTableAddr());
					_tile.TileAddr = (tileIndex << 4) | (_videoRamAddr >> 12) | _control.BackgroundPatternAddr;
				}
				break;
			case 256:
				//The rest of the 32 horizontal increments (the first was at 8).
				if(_prevRenderingEnabled) {
					for(int i = 0; i < 31; i++) {
						IncHorizontalScrolling();
					}
					IncVerticalScrolling();
				}
				break;
			case 257:
				if(_prevRenderingEnabled) {
					_videoRamAddr = (_videoRamAddr & ~0x041F) | (_tmpVideoRamAddr & 0x041F);
				}
				if(rendering) {
					_spriteRamAddr = 0;
				}
				break;
			case 280:
				if(rendering && _scanline == -1) {
					_videoRamAddr = (_videoRamAddr & ~0x7BE0) | (_tmpVideoRamAddr & 0x7BE0);
				}
				break;
			case 328:
			case 336:
				if(_prevRenderingEnabled) {
					IncHorizontalScrolling();
				}
				break;
			case 337:
			case 339:
				_mapper->SetPpuLiteBusy(false);
				if(rendering) {
					_tile.TileAddr = ReadVram(GetNameTableAddr());
					if(_scanline == -1 && _cycle == 339 && (_frameCount & 0x01) && _region == ConsoleRegion::Ntsc && GetPpuModel() == PpuModel::Ppu2C02) {
						_cycle = 340;
					}
				}
				break;
		}
		return;
	}
	if(_cycle <= 256) {
		LoadTileInfo();

		if(_prevRenderingEnabled && (_cycle & 0x07) == 0) {
			IncHorizontalScrolling();
			if(_cycle == 256) {
				IncVerticalScrolling();
			}
		}

		if(_scanline >= 0) {
			//RetroPlug: fast video: a prep line runs in full but its pixels would be wrong (its own first tiles and
			//sprites came from an event-only line), so it writes none.
			if(!_rpNoDraw) {
				((T*)this)->DrawPixel();
			}
			ShiftTileRegisters();

			//"Secondary OAM clear and sprite evaluation do not occur on the pre-render line"
			ProcessSpriteEvaluation();
		} else if(_cycle < 9) {
			//Pre-render scanline logic
			if(_cycle == 1) {
				_statusFlags.VerticalBlank = false;
				_console->GetCpu()->ClearNmiFlag();
			}
			if(_spriteRamAddr >= 0x08 && IsRenderingEnabled() && !_settings->GetNesConfig().DisableOamAddrBug) {
				//This should only be done if rendering is enabled (otherwise oam_stress test fails immediately)
				//"If OAMADDR is not less than eight when rendering starts, the eight bytes starting at OAMADDR & 0xF8 are copied to the first eight bytes of OAM"
				WriteSpriteRam(_cycle - 1, ReadSpriteRam((_spriteRamAddr & 0xF8) + _cycle - 1));
			}
		}
	} else if(_cycle >= 257 && _cycle <= 320) {
		if(_cycle == 257) {
			_spriteIndex = 0;
			memset(_hasSprite, 0, sizeof(_hasSprite));
			if(_prevRenderingEnabled) {
				//copy horizontal scrolling value from t
				_videoRamAddr = (_videoRamAddr & ~0x041F) | (_tmpVideoRamAddr & 0x041F);
			}
		}
		if(IsRenderingEnabled()) {
			//"OAMADDR is set to 0 during each of ticks 257-320 (the sprite tile loading interval) of the pre-render and visible scanlines." (When rendering)
			_spriteRamAddr = 0;

			switch((_cycle - 257) % 8) {
				//Garbage NT sprite fetch (257, 265, 273, etc.) - Required for proper MC-ACC IRQs (MMC3 clone)
				case 0: ReadVram(GetNameTableAddr()); break;

				//Garbage AT sprite fetch
				case 2: ReadVram(GetAttributeAddr()); break;

				//Cycle 260, 268, etc.  This is an approximation (each tile is actually loaded in 8 steps (e.g from 257 to 264))
				case 4: LoadSpriteTileInfo(); break;
			}

			if(_scanline == -1 && _cycle >= 280 && _cycle <= 304) {
				//copy vertical scrolling value from t
				_videoRamAddr = (_videoRamAddr & ~0x7BE0) | (_tmpVideoRamAddr & 0x7BE0);
			}
			// Load the extra sprites before tile loading starts (which matters for MMC5)
			// The CHR banks are switched back to the bg tileset in LoadTileInfo on cycle 321
			// and the extra sprites will potentially read from the wrong banks
			if(_cycle == 320) {
				LoadExtraSprites();
			}
		}
	} else if(_cycle >= 321 && _cycle <= 336) {
		LoadTileInfo();

		if(_cycle == 321) {
			if(IsRenderingEnabled()) {
				_oamCopybuffer = _secondarySpriteRam[0];
			}
		} else if(_prevRenderingEnabled && (_cycle == 328 || _cycle == 336)) {
			_lowBitShift <<= 8;
			_highBitShift <<= 8;
			IncHorizontalScrolling();
		}
	} else if(_cycle == 337 || _cycle == 339) {
		if(IsRenderingEnabled()) {
			_tile.TileAddr = ReadVram(GetNameTableAddr());

			if(_scanline == -1 && _cycle == 339 && (_frameCount & 0x01) && _region == ConsoleRegion::Ntsc && GetPpuModel() == PpuModel::Ppu2C02) {
				//This behavior is NTSC-specific - PAL frames are always the same number of cycles
				//"With rendering enabled, each odd PPU frame is one PPU clock shorter than normal" (skip from 339 to 0, going over 340)
				_cycle = 340;
			}
		}
	}
}

template<class T> void NesPpu<T>::ProcessSpriteEvaluationStart()
{
	_sprite0Added = false;
	_spriteInRange = false;
	_secondaryOamAddr = 0;

	_overflowBugCounter = 0;

	_oamCopyDone = false;

	//Sprite evaluation does not necessarily start on the first byte of OAM
	//it can start on any byte (based on the OAM address in 2003), and interprets
	//that byte as the "sprite 0" Y coordinate.
	_spriteAddrH = (_spriteRamAddr >> 2) & 0x3F;
	_spriteAddrL = _spriteRamAddr & 0x03;

	_firstVisibleSpriteAddr = _spriteAddrH * 4;
	_lastVisibleSpriteAddr = _firstVisibleSpriteAddr;
}

template<class T> void NesPpu<T>::ProcessSpriteEvaluationEnd()
{
	_sprite0Visible = _sprite0Added;

	//Add 3 to address to count any partially-copied sprite.
	//If eval is misaligned and wraps back to the start of OAM, the copy can
	//be stopped mid-sprite (e.g only 1 to 3 bytes are copied to secondary OAM)
	_spriteCount = ((_secondaryOamAddr + 3) >> 2);

	if(_settings->GetNesConfig().EnablePpuSpriteEvalBug) {
		//(Not entirely confirmed - but matches observed behavior)
		//For early PPUs (2C02B and earlier), after sprite eval wraps back to the start of OAM,
		//all subsequent sprites appear to be considered as "out of range", causing only their
		//Y coordinate to be copied to secondary OAM, and then skipping to the next sprite.
		//However, if the last Y position copied to secondary OAM by this process happens to be 
		//"in range", it will be end up being shown as a sprite. The sprite's remaining 3 bytes
		//will be $FF (because secondary OAM was cleared at the start of the scanline), causing
		//it to display pixels from sprite tile $FF at X=255, with h+v mirroring and sprite palette 3.
		bool inRange = (_scanline >= _oamCopybuffer && _scanline < _oamCopybuffer + (_control.LargeSprites ? 16 : 8));
		if(inRange && _spriteCount < 8) {
			_spriteCount++;
		}
	}
}

template<class T> void NesPpu<T>::ProcessSpriteEvaluation()
{
	if(IsRenderingEnabled() || (_region == ConsoleRegion::Pal && _scanline >= _palSpriteEvalScanline)) {
		if(_cycle < 65) {
			//Clear secondary OAM at between cycle 1 and 64
			_oamCopybuffer = 0xFF;
			_secondarySpriteRam[(_cycle - 1) >> 1] = 0xFF;
		} else {
			if(_cycle & 0x01) {
				if(_cycle == 65) {
					ProcessSpriteEvaluationStart();
				}

				//Read a byte from the primary OAM on odd cycles
				_oamCopybuffer = ReadSpriteRam(_spriteRamAddr);
			} else {
				if(_cycle == 256) {
					ProcessSpriteEvaluationEnd();
				}

				if(_oamCopyDone && !_settings->GetNesConfig().EnablePpuSpriteEvalBug) {
					_spriteAddrH = (_spriteAddrH + 1) & 0x3F;
					if(_secondaryOamAddr >= 0x20) {
						//"As seen above, a side effect of the OAM write disable signal is to turn writes to the secondary OAM into reads from it."
						_oamCopybuffer = _secondarySpriteRam[_secondaryOamAddr & 0x1F];
					}
				} else {
					if(!_spriteInRange && _scanline >= _oamCopybuffer && _scanline < _oamCopybuffer + (_control.LargeSprites ? 16 : 8)) {
						_spriteInRange = !_oamCopyDone;
					}

					if(_secondaryOamAddr < 0x20) {
						//Copy 1 byte to secondary OAM
						_secondarySpriteRam[_secondaryOamAddr] = _oamCopybuffer;

						if(_spriteInRange) {
							if(_cycle == 66) {
								//If the first Y coordinate we load is in range, set the sprite 0 flag
								//This happens even if this isn't actually the first sprite in OAM
								//(i.e because OAMADDR was not 0 when evaluation started)
								_sprite0Added = true;
							}

							_spriteAddrL++;
							_secondaryOamAddr++;

							if(_spriteAddrL >= 4) {
								_spriteAddrH = (_spriteAddrH + 1) & 0x3F;
								_spriteAddrL = 0;

								if(_spriteAddrH == 0) {
									_oamCopyDone = true;
								}
							}

							//Note: Using "(_secondaryOamAddr & 0x03) == 0" instead of "_spriteAddrL == 0" is required
							//to replicate a hardware bug noticed in oam_flicker_test_reenable when disabling & re-enabling
							//rendering on a single scanline
							if((_secondaryOamAddr & 0x03) == 0) {
								//Done copying all 4 bytes
								_spriteInRange = false;
								_lastVisibleSpriteAddr = (_spriteAddrH - 1) * 4;

								if(_spriteAddrL != 0) {
									//Normally, if the sprite eval started on a non-multiple-of-4 address, it would
									//resync here and start reading the first byte of next entry as the Y value.
									//But if the last byte read/copied, interpreted as a Y coordinate, has a value
									//that makes it fall "in range" with the current scanline, then the lower 2 bits
									//of the address aren't reset, which means the next sprite will also be interpreted incorrectly
									bool inRange = (_scanline >= _oamCopybuffer && _scanline < _oamCopybuffer + (_control.LargeSprites ? 16 : 8));
									if(!inRange) {
										_spriteAddrL = 0;
									}
								}
							}
						} else {
							//Nothing to copy, skip to next sprite
							_spriteAddrH = (_spriteAddrH + 1) & 0x3F;
							_spriteAddrL = 0;
							if(_spriteAddrH == 0) {
								_oamCopyDone = true;
							}
						}
					} else {
						//"As seen above, a side effect of the OAM write disable signal is to turn writes to the secondary OAM into reads from it."
						_oamCopybuffer = _secondarySpriteRam[_secondaryOamAddr & 0x1F];

						//8 sprites have been found, check next sprite for overflow + emulate PPU bug
						if(_oamCopyDone) {
							//Skip to next sprite (this scenario only happens when the X=255 sprite bug emulation is enabled)
							_spriteAddrH = (_spriteAddrH + 1) & 0x3F;
							_spriteAddrL = 0;
						} else if(_spriteInRange) {
							//Sprite is visible, consider this to be an overflow
							_statusFlags.SpriteOverflow = true;
							_spriteAddrL = (_spriteAddrL + 1);
							if(_spriteAddrL == 4) {
								_spriteAddrH = (_spriteAddrH + 1) & 0x3F;
								_spriteAddrL = 0;
							}

							if(_overflowBugCounter == 0) {
								_overflowBugCounter = 3;
							} else if(_overflowBugCounter > 0) {
								_overflowBugCounter--;
								if(_overflowBugCounter == 0) {
									//"After it finishes "fetching" this sprite(and setting the overflow flag), it realigns back at the beginning of this line and then continues here on the next sprite"
									_oamCopyDone = true;
									_spriteAddrL = 0;
								}
							}
						} else {
							//Sprite isn't on this scanline, trigger sprite evaluation bug - increment both H & L at the same time
							_spriteAddrH = (_spriteAddrH + 1) & 0x3F;
							_spriteAddrL = (_spriteAddrL + 1) & 0x03;

							if(_spriteAddrH == 0) {
								_oamCopyDone = true;
							}
						}
					}
				}
				_spriteRamAddr = (_spriteAddrL & 0x03) | (_spriteAddrH << 2);
			}
		}
	}
}

template<class T> uint8_t NesPpu<T>::ReadSpriteRam(uint8_t addr)
{
	if(!_enableOamDecay) {
		return _spriteRam[addr];
	} else {
		uint64_t elapsedCycles = _console->GetCpu()->GetCycleCount() - _oamDecayCycles[addr >> 3];
		if(elapsedCycles <= NesPpu<T>::OamDecayCycleCount) {
			_oamDecayCycles[addr >> 3] = _console->GetCpu()->GetCycleCount();
		} else {
			if(_mask.SpritesEnabled) {
				//When debugging with the break on decayed oam read flag turned on, break (only if sprite rendering is enabled to avoid false positives)
				_emu->BreakIfDebugging(CpuType::Nes, BreakSource::NesBreakOnDecayedOamRead);
			}

			//If this 8-byte row hasn't been read/written to in over 3000 cpu cycles (~1.7ms),
			//decay the row (set it to addr, clear the bits that don't exist on some bytes)
			for(int i = 0; i < 8; i++) {
				int sprAddr = (addr & 0xF8) | i;
				_spriteRam[sprAddr] = (sprAddr & 0x03) == 0x02 ? (sprAddr & 0xE3) : sprAddr;
			}
		}
		return _spriteRam[addr];
	}
}

template<class T> void NesPpu<T>::WriteSpriteRam(uint8_t addr, uint8_t value)
{
	_spriteRam[addr] = value;
	if(_enableOamDecay) {
		_oamDecayCycles[addr >> 3] = _console->GetCpu()->GetCycleCount();
	}
}

template<class T> uint16_t* NesPpu<T>::GetScreenBuffer(bool previousBuffer, bool processGrayscaleEmphasisBits)
{
	if(!previousBuffer && processGrayscaleEmphasisBits) {
		UpdateGrayscaleAndIntensifyBits();
	}
	return previousBuffer ? ((_currentOutputBuffer == _outputBuffers[0]) ? _outputBuffers[1] : _outputBuffers[0]) : _currentOutputBuffer;
}

template<class T> void NesPpu<T>::DebugCopyOutputBuffer(uint16_t *target)
{
	memcpy(target, _currentOutputBuffer, NesConstants::ScreenPixelCount * sizeof(uint16_t));
}

template<class T> void NesPpu<T>::SendFrame()
{
	UpdateGrayscaleAndIntensifyBits();

	_emu->ProcessEvent(EventType::EndFrame);

	void* frameData = ((T*)this)->OnBeforeSendFrame();

	if(_console->IsVsMainConsole()) {
		_emu->GetNotificationManager()->SendNotification(ConsoleNotificationType::PpuFrameDone, _currentOutputBuffer);
	}

	//Get phase at the start of the current frame (341*241 cycles ago)
	uint32_t videoPhase = ((_masterClock / _masterClockDivider) - 82181) % 3;
	NesConfig& cfg = _console->GetNesConfig();
	if(_region != ConsoleRegion::Ntsc || cfg.PpuExtraScanlinesAfterNmi != 0 || cfg.PpuExtraScanlinesBeforeNmi != 0) {
		//Force 2-phase pattern for PAL or when overclocking is used
		videoPhase = _frameCount & 0x01;
	}

	// RetroPlug: one frame object for this PPU, refilled instead of constructed per frame, so the input snapshot it
	// carries reuses its storage (see RenderedFrame::Reset).
	_renderedFrame.Reset(_currentOutputBuffer, NesConstants::ScreenWidth, NesConstants::ScreenHeight, 1.0, _frameCount, videoPhase);
	_renderedFrame.SetInputData(_console->GetControlManager()->GetPortStates());
	_renderedFrame.Data = frameData; //HD packs

	//RetroPlug: fast video: a VS system (mapper 99) is off fast video's mapper list, so every frame it sends is full.
	if(_console->GetVsMainConsole() || _console->GetVsSubConsole()) {
		SendFrameVsDualSystem();
		if(_console->IsVsMainConsole()) {
			_emu->ProcessEndOfFrame();
		}
	} else {
		bool forRewind = _emu->GetRewindManager()->IsRewinding();
		//RetroPlug: fast video: a lite frame drew nothing, and its picture is the one already published: the decoder
		//(and the system's frame buffer behind it) keeps that one, version and all.
		if(_rpFrameKind != RpFrame::Lite) {
			_emu->GetVideoDecoder()->UpdateFrame(_renderedFrame, forRewind, forRewind);
			_rpLastPublished = _currentOutputBuffer;
		}
		_emu->ProcessEndOfFrame();
	}

	_enableOamDecay = _settings->GetNesConfig().EnableOamDecay;
}

template<class T> void NesPpu<T>::SendFrameVsDualSystem()
{
	NesConfig& cfg = _settings->GetNesConfig();
	bool forRewind = _emu->GetRewindManager()->IsRewinding();

	// RetroPlug: refilled in place, as the main frame is (see RenderedFrame::Reset).
	_vsRenderedFrame.Reset(_currentOutputBuffer, NesConstants::ScreenWidth, NesConstants::ScreenHeight, 1.0, _frameCount);
	_vsRenderedFrame.SetInputData(_console->GetControlManager()->GetPortStates());

	if(cfg.VsDualVideoOutput == VsDualOutputOption::MainSystemOnly && _console->IsVsMainConsole()) {
		_emu->GetVideoDecoder()->UpdateFrame(_vsRenderedFrame, forRewind, forRewind);
	} else if(cfg.VsDualVideoOutput == VsDualOutputOption::SubSystemOnly && !_console->IsVsMainConsole()) {
		_emu->GetVideoDecoder()->UpdateFrame(_vsRenderedFrame, forRewind, forRewind);
	} else if(cfg.VsDualVideoOutput == VsDualOutputOption::Both) {
		if(_console->IsVsMainConsole()) {
			uint16_t* mergedBuffer = new uint16_t[NesConstants::ScreenWidth * NesConstants::ScreenHeight * 2];

			uint16_t* in1 = _currentOutputBuffer;
			uint16_t* in2 = ((NesPpu<T>*)_console->GetVsSubConsole()->GetPpu())->_currentOutputBuffer;
			uint16_t* out = mergedBuffer;
			for(int i = 0; i < NesConstants::ScreenHeight; i++) {
				memcpy(out, in1, NesConstants::ScreenWidth * sizeof(uint16_t));
				out += NesConstants::ScreenWidth;
				in1 += NesConstants::ScreenWidth;
				memcpy(out, in2, NesConstants::ScreenWidth * sizeof(uint16_t));
				out += NesConstants::ScreenWidth;
				in2 += NesConstants::ScreenWidth;
			}

			_mergedRenderedFrame.Reset(mergedBuffer, NesConstants::ScreenWidth*2, NesConstants::ScreenHeight, 1.0, _frameCount);
			_mergedRenderedFrame.SetInputData(_console->GetControlManager()->GetPortStates());
			_emu->GetVideoDecoder()->UpdateFrame(_mergedRenderedFrame, true, forRewind);
			delete[] mergedBuffer;
		}
	}
}

template<class T> void NesPpu<T>::BeginVBlank()
{
	TriggerNmi();
}

template<class T> void NesPpu<T>::TriggerNmi()
{
	if(_control.NmiOnVerticalBlank) {
		_console->GetCpu()->SetNmiFlag();
	}
}

template<class T> void NesPpu<T>::UpdateApuStatus()
{
	NesApu* apu = _console->GetApu();
	apu->SetApuStatus(true);
	if(_scanline > 240) {
		if(_scanline > _standardVblankEnd) {
			//Disable APU for extra lines after NMI
			apu->SetApuStatus(false);
		} else if(_scanline >= _standardNmiScanline && _scanline < _nmiScanline) {
			//Disable APU for extra lines before NMI
			apu->SetApuStatus(false);
		}
	}
}

template<class T> void NesPpu<T>::DebugUpdateFrameBuffer(bool toGrayscale)
{
	//Clear output buffer for "Draw partial frame" feature
	if(toGrayscale) {
		for(int i = 0; i < NesConstants::ScreenPixelCount; i++) {
			_currentOutputBuffer[i] &= 0x30;
		}
	} else {
		memset(_currentOutputBuffer, 0, NesConstants::ScreenPixelCount * 2);
	}
}

template<class T> void NesPpu<T>::SetOamCorruptionFlags()
{
	if(!_console->GetNesConfig().EnablePpuOamRowCorruption) {
		return;
	}

	//Note: Still pending more research, but this currently matches a portion of the issues that have been observed
	//When rendering is disabled in some sections of the screen, either:
	// A- During Secondary OAM clear (first ~64 cycles)
	// B- During OAM tile fetching (cycle ~256 to cycle ~320)
	//then OAM memory gets corrupted the next time the PPU starts rendering again (usually at the start of the next frame)
	//This usually causes the first "row" of OAM (the first 8 bytes) to get copied over another, causing some sprites to be missing
	//and causing an extra set of the first 2 sprites to appear on the screen (not possible to see them except via any overflow they may cause)

	if(_cycle >= 0 && _cycle < 64) {
		//Every 2 dots causes the corruption to shift down 1 OAM row (8 bytes)
		_corruptOamRow[_cycle >> 1] = true;
	} else if(_cycle >= 256 && _cycle < 320) {
		//This section is in 8-dot segments.
		//The first 3 dot increment the corrupted row by 1, and then the last 5 dots corrupt the next row for 5 dots.
		uint8_t base = (_cycle - 256) >> 3;
		uint8_t offset = std::min<uint8_t>(3, (_cycle - 256) & 0x07);
		_corruptOamRow[base * 4 + offset] = true;
	}
}

template<class T> void NesPpu<T>::ProcessOamCorruption()
{
	if(!_console->GetNesConfig().EnablePpuOamRowCorruption) {
		return;
	}

	//Copy first OAM row over another row, as needed by corruption flags (can be over itself, which causes no actual harm)
	for(int i = 0; i < 32; i++) {
		if(_corruptOamRow[i]) {
			if(i > 0) {
				memcpy(_spriteRam + i * 8, _spriteRam, 8);
			}
			_corruptOamRow[i] = false;
		}
	}
}

template<class T> void NesPpu<T>::Exec()
{
	if(_cycle < 340) {
		//Process cycles 1 to 340
		_cycle++;

		if(_scanline < 240) {
			((T*)this)->ProcessScanline();
		} else if(_cycle == 1 && _scanline == _nmiScanline) {
			if(!_preventVblFlag) {
				_statusFlags.VerticalBlank = true;
				BeginVBlank();
			}
			_preventVblFlag = false;
		} else if(_region == ConsoleRegion::Pal && _scanline >= _palSpriteEvalScanline) {
			//"On a PAL machine, because of its extended vertical blank, the PPU begins refreshing OAM roughly 21 scanlines after NMI[2], to prevent it 
			//from decaying during the longer hiatus of rendering. Additionally, it will continue to refresh during the visible portion of the screen 
			//even if rendering is disabled. Because of this, OAM DMA must be done near the beginning of vertical blank on PAL, and everywhere else 
			//it is liable to conflict with the refresh. Since the refresh can't be disabled like on the NTSC hardware, OAM decay does not occur at all on the PAL NES."
			if(_cycle <= 256) {
				ProcessSpriteEvaluation();
			} else if(_cycle >= 257 && _cycle < 320) {
				_spriteRamAddr = 0;
			}
		}
	} else {
		//Process cycle 0
		ProcessScanlineFirstCycle();
	}

	if(_needStateUpdate) {
		UpdateState();
	}

	_emu->ProcessPpuCycle<CpuType::Nes>();
}

template<class T> void NesPpu<T>::ProcessScanlineFirstCycle()
{
	_cycle = 0;
	if(++_scanline > _vblankEnd) {
		_lastUpdatedPixel = -1;
		_scanline = -1;
		RpPlanFrame(); //RetroPlug: fast video: the frame's plan, where its picture begins

		//Force prerender scanline sprite fetches to load the dummy $FF tiles (fixes shaking in Ninja Gaiden 3 stage 1 after beating boss)
		_spriteCount = 0;

		if(_renderingEnabled) {
			ProcessOamCorruption();
		}

		_emu->ProcessEvent(EventType::StartFrame);

		UpdateMinimumDrawCycles();
	}

	//RetroPlug: fast video: the line's mode.
	if(_rpFast) {
		RpPlanLine();
	}

	UpdateApuStatus();

	if(_scanline == _console->GetNesConfig().InputScanline) {
		_console->GetControlManager()->UpdateControlDevices();
		//_console->GetControlManager()->UpdateInputState();
	}

	//Cycle = 0
	if(_scanline < 240) {
		if(_scanline == -1) {
			_statusFlags.SpriteOverflow = false;
			_statusFlags.Sprite0Hit = false;
			_allowFullPpuAccess = true;

			//RetroPlug: fast video: a lite frame draws nothing and shows the last published picture, so it runs in that
			//picture's buffer: what reads the buffer in progress (a Zapper's light sense, the savestate screenshot) finds
			//the lines the stock PPU has drawn by then (the same picture). RpSeedDrawBuffer moves it if it starts drawing.
			if(_rpFast && _rpFrameKind == RpFrame::Lite && _rpLastPublished) {
				_currentOutputBuffer = _rpLastPublished;
			} else {
				//Switch to alternate output buffer (VideoDecoder may still be decoding the last frame buffer)
				_currentOutputBuffer = (_currentOutputBuffer == _outputBuffers[0]) ? _outputBuffers[1] : _outputBuffers[0];
				//RetroPlug: fast video: a partial frame draws over the last published picture.
				if(_rpFast && _rpFrameKind == RpFrame::Partial && _rpLastPublished && _rpLastPublished != _currentOutputBuffer) {
					memcpy(_currentOutputBuffer, _rpLastPublished, NesConstants::ScreenPixelCount * sizeof(uint16_t));
				}
			}
			_emu->AddDebugEvent<CpuType::Nes>(DebugEventType::BgColorChange);
		} else if(_prevRenderingEnabled) {
			if(_scanline > 0 || (!(_frameCount & 0x01) || _region != ConsoleRegion::Ntsc || GetPpuModel() != PpuModel::Ppu2C02)) {
				//Set bus address to the tile address calculated from the unused NT fetches at the end of the previous scanline
				//This doesn't happen on scanline 0 if the last dot of the previous frame was skipped
				SetBusAddress((_tile.TileAddr << 4) | (_videoRamAddr >> 12) | _control.BackgroundPatternAddr);
			}
		}
	} else if(_scanline == 240) {
		//At the start of vblank, the bus address is set back to VideoRamAddr.
		//According to Visual NES, this occurs on scanline 240, cycle 1, but is done here on cycle 0 for performance reasons
		SetBusAddress(_videoRamAddr & 0x3FFF);
		_emu->AddDebugEvent<CpuType::Nes>(DebugEventType::BgColorChange);
		SendFrame();
		_frameCount++;
	}
}

template<class T> void NesPpu<T>::UpdateState()
{
	_needStateUpdate = false;

	//Rendering enabled flag is apparently set with a 1 cycle delay (i.e setting it at cycle 5 will render cycle 6 like cycle 5 and then take the new settings for cycle 7)
	if(_prevRenderingEnabled != _renderingEnabled) {
		_emu->AddDebugEvent<CpuType::Nes>(DebugEventType::BgColorChange);
		_prevRenderingEnabled = _renderingEnabled;
		if(_scanline < 240) {
			if(_prevRenderingEnabled) {
				//Rendering was just enabled, perform oam corruption if any is pending
				ProcessOamCorruption();
			} else if(!_prevRenderingEnabled) {
				//Rendering was just disabled by a write to $2001, check for oam row corruption glitch
				SetOamCorruptionFlags();

				//When rendering is disabled midscreen, set the vram bus back to the value of 'v'
				SetBusAddress(_videoRamAddr & 0x3FFF);
				
				if(_cycle >= 65 && _cycle <= 256) {
					//Disabling rendering during OAM evaluation will trigger a glitch causing the current address to be incremented by 1
					//The increment can be "delayed" by 1 PPU cycle depending on whether or not rendering is disabled on an even/odd cycle
					//e.g, if rendering is disabled on an even cycle, the following PPU cycle will increment the address by 5 (instead of 4)
					//     if rendering is disabled on an odd cycle, the increment will wait until the next odd cycle (at which point it will be incremented by 1)
					//In practice, there is no way to see the difference, so we just increment by 1 at the end of the next cycle after rendering was disabled
					_spriteRamAddr++;

					//Also corrupt H/L to replicate a bug found in oam_flicker_test_reenable when rendering is disabled around scanlines 128-136
					//Reenabling the causes the OAM evaluation to restart misaligned, and ends up generating a single sprite that's offset by 1
					//such that it's Y=tile index, index = attributes, attributes = x, and X = the next sprite's Y value
					_spriteAddrH = (_spriteRamAddr >> 2) & 0x3F;
					_spriteAddrL = _spriteRamAddr & 0x03;
				}
			}
		}
	}

	if(_renderingEnabled != (_mask.BackgroundEnabled | _mask.SpritesEnabled)) {
		_renderingEnabled = _mask.BackgroundEnabled | _mask.SpritesEnabled;
		_needStateUpdate = true;
	}
	
	if(_updateVramAddrDelay > 0) {
		_updateVramAddrDelay--;
		if(_updateVramAddrDelay == 0) {
			if(_console->GetNesConfig().EnablePpu2006ScrollGlitch && _scanline < 240 && IsRenderingEnabled()) {
				//When a $2006 address update lands on the Y or X increment, the written value is bugged and is ANDed with the incremented value
				if(_cycle == 257) {
					_videoRamAddr &= _updateVramAddr;
					_emu->BreakIfDebugging(CpuType::Nes, BreakSource::NesBreakOnPpuScrollGlitch);
				} else if(_cycle > 0 && (_cycle & 0x07) == 0 && (_cycle <= 256 || _cycle > 320)) {
					_videoRamAddr = (_updateVramAddr & ~0x41F) | (_videoRamAddr & _updateVramAddr & 0x41F);
					_emu->BreakIfDebugging(CpuType::Nes, BreakSource::NesBreakOnPpuScrollGlitch);
				} else {
					_videoRamAddr = _updateVramAddr;
				}
			} else {
				_videoRamAddr = _updateVramAddr;
			}

			//The glitches updates corrupt both V and T, so set the new value of V back into T
			_tmpVideoRamAddr = _videoRamAddr;

			if(_scanline >= 240 || !IsRenderingEnabled()) {
				//Only set the VRAM address on the bus if the PPU is not rendering
				//More info here: https://forums.nesdev.com/viewtopic.php?p=132145#p132145
				//Trigger bus address change when setting the vram address - needed by MMC3 IRQ counter
				//"4) Should be clocked when A12 changes to 1 via $2006 write"
				SetBusAddress(_videoRamAddr & 0x3FFF);
			}

			_emu->AddDebugEvent<CpuType::Nes>(DebugEventType::BgColorChange);
		} else {
			_needStateUpdate = true;
		}
	}

	if(_ignoreVramRead > 0) {
		_ignoreVramRead--;
		if(_ignoreVramRead > 0) {
			_needStateUpdate = true;
		}
	}

	if(_needVideoRamIncrement) {
		//Delay vram address increment by 1 ppu cycle after a read/write to 2007
		//This allows the full_palette tests to properly display single-pixel glitches 
		//that display the "wrong" color on the screen until the increment occurs (matches hardware)
		_needVideoRamIncrement = false;
		UpdateVideoRamAddr();
	}
}

template<class T> uint32_t NesPpu<T>::GetPixelBrightness(uint8_t x, uint8_t y)
{
	//Used by Zapper, gives a rough approximation of the brightness level of the specific pixel
	uint16_t pixelData = (_currentOutputBuffer[y << 8 | x] & _paletteRamMask) | _intensifyColorBits;
	return NesDefaultVideoFilter::GetDefaultPixelBrightness(pixelData, GetPpuModel());
}

template<class T> void NesPpu<T>::Serialize(Serializer& s)
{
	SVArray(_paletteRam, 0x20);
	SVArray(_spriteRam, 0x100);
	SVArray(_secondarySpriteRam, 0x20);
	SVArray(_openBusDecayStamp, 8);

	SV(_spriteRamAddr); SV(_videoRamAddr); SV(_xScroll); SV(_tmpVideoRamAddr); SV(_writeToggle);
	SV(_highBitShift); SV(_lowBitShift); SV(_control.VerticalWrite); SV(_control.SpritePatternAddr); SV(_control.BackgroundPatternAddr); SV(_control.LargeSprites); SV(_control.NmiOnVerticalBlank);
	SV(_mask.Grayscale); SV(_mask.BackgroundMask); SV(_mask.SpriteMask); SV(_mask.BackgroundEnabled); SV(_mask.SpritesEnabled); SV(_mask.IntensifyRed); SV(_mask.IntensifyGreen);
	SV(_mask.IntensifyBlue); SV(_paletteRamMask); SV(_intensifyColorBits); SV(_statusFlags.SpriteOverflow); SV(_statusFlags.Sprite0Hit); SV(_statusFlags.VerticalBlank); SV(_scanline);
	SV(_cycle); SV(_frameCount); SV(_memoryReadBuffer); SV(_region);

	SV(_ppuBusAddress); SV(_masterClock);

	if(s.GetFormat() != SerializeFormat::Map) {
		//Hide these entries from the Lua API
		SV(_currentTilePalette);
		SV(_tile.LowByte);
		SV(_tile.HighByte);
		SV(_tile.PaletteOffset);
		SV(_tile.TileAddr);
		SV(_previousTilePalette);

		SV(_spriteIndex);
		SV(_spriteCount);
		SV(_spriteAddrH);
		SV(_spriteAddrL);
		SV(_sprite0Added);
		SV(_sprite0Visible);
		SV(_oamCopybuffer);
		SV(_secondaryOamAddr);
		SV(_spriteInRange);
		SV(_prevRenderingEnabled);
		SV(_renderingEnabled);
		SV(_openBus);
		SV(_ignoreVramRead);

		SV(_oamCopyDone);
		SV(_needStateUpdate);
		SV(_preventVblFlag);
		SV(_needVideoRamIncrement);
		SV(_overflowBugCounter);
		SV(_updateVramAddr);
		SV(_updateVramAddrDelay);

		SV(_allowFullPpuAccess);

		for(int i = 0; i < _spriteCount; i++) {
			SVI(_spriteTiles[i].SpriteX); SVI(_spriteTiles[i].LowByte); SVI(_spriteTiles[i].HighByte); SVI(_spriteTiles[i].PaletteOffset); SVI(_spriteTiles[i].HorizontalMirror); SVI(_spriteTiles[i].BackgroundPriority);
		}
	}

	if(!s.IsSaving()) {
		UpdateTimings(_region);
		UpdateMinimumDrawCycles();
		UpdateGrayscaleAndIntensifyBits();

		for(int i = 0; i < 0x20; i++) {
			//Set oam decay cycle to the current cycle to ensure it doesn't decay when loading a state
			_oamDecayCycles[i] = _console->GetCpu()->GetCycleCount();
		}

		memset(_corruptOamRow, 0, sizeof(_corruptOamRow));

		for(int i = 0; i < 257; i++) {
			_hasSprite[i] = true;
		}

		_lastUpdatedPixel = -1;

		UpdateApuStatus();
		RpResetFastVideo(); //RetroPlug: fast video
	}
}

template NesPpu<DefaultNesPpu>::NesPpu(NesConsole* console);
template uint16_t* NesPpu<DefaultNesPpu>::GetScreenBuffer(bool previousBuffer, bool processGrayscaleEmphasisBits);
template void NesPpu<DefaultNesPpu>::Exec();
template uint32_t NesPpu<DefaultNesPpu>::GetPixelBrightness(uint8_t x, uint8_t y);

template NesPpu<NsfPpu>::NesPpu(NesConsole* console);
template uint16_t* NesPpu<NsfPpu>::GetScreenBuffer(bool previousBuffer, bool processGrayscaleEmphasisBits);
template void NesPpu<NsfPpu>::Exec();
template uint32_t NesPpu<NsfPpu>::GetPixelBrightness(uint8_t x, uint8_t y);

template NesPpu<HdNesPpu>::NesPpu(NesConsole* console);
template uint16_t* NesPpu<HdNesPpu>::GetScreenBuffer(bool previousBuffer, bool processGrayscaleEmphasisBits);
template void NesPpu<HdNesPpu>::Exec();
template uint32_t NesPpu<HdNesPpu>::GetPixelBrightness(uint8_t x, uint8_t y);

template NesPpu<HdBuilderPpu>::NesPpu(NesConsole* console);
template uint16_t* NesPpu<HdBuilderPpu>::GetScreenBuffer(bool previousBuffer, bool processGrayscaleEmphasisBits);
template void NesPpu<HdBuilderPpu>::Exec();
template uint32_t NesPpu<HdBuilderPpu>::GetPixelBrightness(uint8_t x, uint8_t y);
