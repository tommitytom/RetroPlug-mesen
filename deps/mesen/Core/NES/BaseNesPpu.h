#pragma once 
#include "pch.h"
#include "NES/INesMemoryHandler.h"
#include "Utilities/ISerializable.h"
#include "NES/NesConstants.h"
#include "NES/NesTypes.h"
#include "Shared/RenderedFrame.h"

enum class ConsoleRegion;

class Emulator;
class BaseMapper;
class SnesControlManager;
class NesConsole;
class EmuSettings;

class BaseNesPpu : public INesMemoryHandler, public ISerializable
{
protected:
	uint64_t _masterClock = 0;
	uint32_t _cycle = 0;
	int16_t _scanline = 0;
	bool _emulatorBgEnabled = false;
	bool _emulatorSpritesEnabled = false;
	//16
	uint16_t _videoRamAddr = 0;
	uint16_t _tmpVideoRamAddr = 0;
	uint16_t _highBitShift = 0;
	uint16_t _lowBitShift = 0;
	uint8_t _masterClockDivider = 0;
	uint8_t _spriteRamAddr = 0;
	uint8_t _openBus = 0;
	uint8_t _xScroll = 0;
	bool _enableOamDecay = false;
	bool _needStateUpdate = false;
	bool _renderingEnabled = false;
	bool _prevRenderingEnabled = false;
	//32
	bool _sprite0Visible = false;
	uint8_t _spriteCount = 0;
	uint8_t _secondaryOamAddr = 0;
	uint8_t _oamCopybuffer = 0;
	bool _spriteInRange = false;
	bool _sprite0Added = false;
	uint8_t _spriteAddrH = 0;
	uint8_t _spriteAddrL = 0;
	uint8_t _overflowBugCounter = 0;
	bool _oamCopyDone = false;
	uint16_t _minimumDrawBgCycle = 0;
	uint16_t _minimumDrawSpriteCycle = 0;
	uint16_t _minimumDrawSpriteStandardCycle = 0;
	//48
	BaseMapper* _mapper = nullptr;
	uint16_t* _currentOutputBuffer = nullptr;

	//RetroPlug: fast video, NesConfig::RpFastVideo: the frame and line plan (NesPpu's RpPlanFrame / RpPlanLine). A LITE
	//frame changed nothing its picture is drawn from since the last drawn frame, so it runs event-only (the fetches and
	//the timing the mapper and the CPU observe, no pixels) and is not published. A FULL frame is the stock PPU. A PARTIAL
	//frame draws only the lines a change can reach, over a copy of the last published picture, each line in one of three
	//modes (_rpLineFull, indexed scanline + 1): 0 event-only, 1 prep (the full PPU writing no pixels: the line before a
	//drawn one evaluates its sprites and fetches its first two tiles), 2 drawn.
	enum class RpFrame : uint8_t { Lite = 0, Full = 1, Partial = 2 };
	bool _rpFast = false;                 //the frame in progress was planned with fast video on
	bool _rpLiteLine = false;             //the line in progress runs event-only
	bool _rpNoDraw = false;               //the line in progress runs in full but writes no pixels
	bool _rpDirty = true;                 //something every line depends on changed since the last drawn frame
	RpFrame _rpFrameKind = RpFrame::Full;
	uint8_t _rpCtrlRaw = 0;               //the last values written to $2000 and $2001, raw (a frame's signature)
	uint8_t _rpMaskRaw = 0;
	uint8_t _rpLastSig[6] = {};           //what the last drawn frame began with: t, fine X, raw $2000/$2001, OAMADDR
	uint8_t _rpLastOam[0x100] = {};       //and its OAM
	uint8_t _rpLineFull[241] = {};
	//RetroPlug: fast video: nametable tile rows a $2007 write changed since the last drawn frame
	bool _rpRowDirty[30] = {};
	bool _rpAnyRowDirty = false;          //RetroPlug: fast video
	bool _rpLineStartedLite = false;      //RetroPlug: fast video: the line in progress began event-only
	uint16_t _rpConvertedAt = 0;          //RetroPlug: fast video: the dot a change took it out of event-only
	uint32_t _rpFramesSinceFull = 0;
	//Frames planned since power-on, by RpFrame, and the lite frames a change in their lines turned partial. A converted
	//frame moves from the lite count to _rpConversions (it is not counted as partial), so lite + full + partial +
	//conversions is exactly the number of frames planned.
	uint32_t _rpFrameCounts[3] = {};
	uint32_t _rpConversions = 0;
	uint16_t* _rpLastPublished = nullptr; //the buffer the last picture handed to the video decoder was drawn in
	////////////////////////
	//64 : end of cache line
	////////////////////////
	uint8_t _paletteRam[0x20] = {};
	uint8_t _secondarySpriteRam[0x20] = {};
	////////////////////////
	//128 : end of cache line
	////////////////////////
	TileInfo _tile = {};
	uint16_t _ppuBusAddress = 0;
	uint16_t _nmiScanline = 0;
	uint8_t _currentTilePalette = 0;
	uint8_t _previousTilePalette = 0;
	uint16_t _intensifyColorBits = 0;
	uint8_t _paletteRamMask = 0;
	uint8_t _updateVramAddrDelay = 0;
	//144
	uint32_t _spriteIndex = 0;
	int32_t _lastUpdatedPixel = 0;
	uint32_t _frameCount = 0;
	uint16_t _updateVramAddr = 0;
	bool _preventVblFlag = false;
	bool _writeToggle = false; //not used in rendering
	//160
	NesSpriteInfo* _lastSprite = nullptr; //used by HD ppu
	NesConsole* _console = nullptr;
	//176
	PpuControlFlags _control = {}; // 8 bytes
	PpuMaskFlags _mask = {}; // 8 bytes
  ////////////////////////
	//192 : end of cache line
	////////////////////////
	uint8_t _spriteRam[0x100] = {};
	////////////////////////
	//448 : end of cache line
	////////////////////////
	bool _hasSprite[257] = {};
	//705
	NesSpriteInfo _spriteTiles[64] = {};

	// RetroPlug: the frame objects SendFrame refills, one per output shape it can emit (the VS dual system has its
	// own, and a merged dual picture its own), so a video frame's input snapshot reuses its storage.
	RenderedFrame _renderedFrame;
	RenderedFrame _vsRenderedFrame;
	RenderedFrame _mergedRenderedFrame;

	Emulator* _emu = nullptr;
	EmuSettings* _settings = nullptr;
	uint16_t* _outputBuffers[2] = {};

	ConsoleRegion _region = {};
	uint16_t _standardVblankEnd = 0;
	uint16_t _standardNmiScanline = 0;
	uint16_t _vblankEnd = 0;
	uint16_t _palSpriteEvalScanline = 0;

	bool _needVideoRamIncrement = false;
	bool _allowFullPpuAccess = false;

	uint8_t _memoryReadBuffer = 0;
	PPUStatusFlags _statusFlags = {};

	uint8_t _firstVisibleSpriteAddr = 0; //For extra sprites
	uint8_t _lastVisibleSpriteAddr = 0; //For extra sprites

	uint32_t _ignoreVramRead = 0;
	int32_t _openBusDecayStamp[8] = {};

	uint64_t _oamDecayCycles[0x40] = {};
	bool _corruptOamRow[32] = {};
	
	bool IsRenderingEnabled();
	void UpdateGrayscaleAndIntensifyBits();
	void UpdateColorBitMasks();
	void UpdateMinimumDrawCycles();

	//RetroPlug: fast video: a picture-affecting change while lines -1..239 run (NesPpu::RpMidFrame). No-op here.
	virtual void RpMidFrame() {}

public:
	virtual void Reset(bool softReset) = 0;
	virtual void Run(uint64_t runTo) = 0;

	//RetroPlug: fast video: something the picture depends on changed where the PPU's own registers cannot see it (a
	//mapper's picture registers or CHR / nametable mapping, a write into PPU memory that bypassed $2007): the next frame
	//is drawn in full, and while a frame is being drawn, every line after this one is. Safe with fast video off.
	void RpMarkDirty() { _rpDirty = true; RpMidFrame(); }
	//RetroPlug: fast video: whether the next frame's plan runs fast video (NesConfig::RpFastVideo on, a PPU that runs it,
	//the Mesen debugger detached): what each frame's plan tests. False on a PPU without fast video (HD packs, NSF).
	virtual bool RpFastVideoOn() { return false; }
	//The frames planned since power-on, by RpFrame (lite, full, partial), the lite frames a change turned partial, and
	//the kind of the frame in progress. For tests and introspection.
	const uint32_t* RpFrameCounts() const { return _rpFrameCounts; }
	uint32_t RpConversions() const { return _rpConversions; }
	uint8_t RpCurrentFrameKind() const { return (uint8_t)_rpFrameKind; }

	uint32_t GetFrameCount() { return _frameCount; }
	uint32_t GetCurrentCycle() { return _cycle; }
	int32_t GetCurrentScanline() { return _scanline; }
	int32_t GetScanlineCount() { return _vblankEnd + 2; }
	uint32_t GetFrameCycle() { return ((_scanline + 1) * 341) + _cycle; }

	virtual uint16_t* GetScreenBuffer(bool previousBuffer, bool processGrayscaleEmphasisBits = false) = 0;
	virtual void UpdateTimings(ConsoleRegion region, bool overclockAllowed = true) = 0;

	void GetState(NesPpuState& state);
	void SetState(NesPpuState& state);

	uint16_t GetCurrentBgColor();

	uint8_t ReadPaletteRam(uint16_t addr);
	void WritePaletteRam(uint16_t addr, uint8_t value);

	void DebugSendFrame();

	// RetroPlug: fill the frame object's input snapshot at activation, on the thread that builds the core, so the
	// first frame the PPU emits does not grow it inside a block. Only the snapshot's storage is sized: no frame is
	// emitted and nothing the next frame carries changes (SendFrame refills it before use).
	void WarmUpFrame(const vector<ControllerData>& inputData)
	{
		_renderedFrame.Reset(nullptr, NesConstants::ScreenWidth, NesConstants::ScreenHeight, 1.0, 0);
		_renderedFrame.SetInputData(inputData);
	}

	virtual PpuModel GetPpuModel() = 0;
	virtual uint32_t GetPixelBrightness(uint8_t x, uint8_t y) = 0;

	virtual void GetMemoryRanges(MemoryRanges& ranges) override {}
	virtual uint8_t ReadRam(uint16_t addr) override { return 0; }
	virtual void WriteRam(uint16_t addr, uint8_t value) override {}

	virtual void Serialize(Serializer& s) override {}
};
