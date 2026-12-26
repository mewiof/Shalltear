#include "TestsPCH.h"

#include "Platform/Windows/WindowsHeaders.h"

#include <ole2.h>
#include <shlobj.h>

#include "Shalltear/Core/Window.h"

#include "FileDragTestSupport.h"
#include "WindowTestSupport.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>

using namespace Shalltear;
using FileDragTestSupport::Listener;

namespace {

	constexpr DWORD ALL_EFFECTS = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;

	HWND HandleOf(Handle<Window> window) {
		return static_cast<HWND>(window->GetNativeHandle().window);
	}

	IDropTarget* DropTargetOf(Handle<Window> window) {
		return static_cast<IDropTarget*>(::GetPropW(HandleOf(window), L"OleDropTargetInterface"));
	}

	class FileSource final : public IDataObject {
	public:
		std::vector<std::wstring> paths;
		bool offered = true;
		bool readable = true;

		HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override {
			*out = nullptr;
			return E_NOINTERFACE;
		}
		ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
		ULONG STDMETHODCALLTYPE Release() override { return 1; }

		HRESULT STDMETHODCALLTYPE GetData(FORMATETC* format, STGMEDIUM* medium) override {
			if (!readable || QueryGetData(format) != S_OK) {
				return DV_E_FORMATETC;
			}
			std::wstring list;
			for (const std::wstring& path : paths) {
				list += path;
				list += L'\0';
			}
			list += L'\0';
			const size_t bytes = list.size() * sizeof(wchar_t);
			medium->tymed = TYMED_HGLOBAL;
			medium->hGlobal = ::GlobalAlloc(GHND, sizeof(DROPFILES) + bytes);
			medium->pUnkForRelease = nullptr;
			auto* header = static_cast<DROPFILES*>(::GlobalLock(medium->hGlobal));
			header->pFiles = sizeof(DROPFILES);
			header->fWide = TRUE;
			std::memcpy(header + 1, list.data(), bytes);
			::GlobalUnlock(medium->hGlobal);
			return S_OK;
		}
		HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* format) override {
			return offered && format->cfFormat == CF_HDROP && (format->tymed & TYMED_HGLOBAL) ? S_OK : DV_E_FORMATETC;
		}
		HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC*) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD, IEnumFORMATETC**) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return E_NOTIMPL; }
	};

	class WindowsFileDragTest : public WindowTest {
	protected:
		void SetUp() override {
			WindowTest::SetUp();
			if (IsSkipped()) {
				return;
			}
			WindowDesc desc = WindowTestSupport::HiddenDesc();
			desc.flags = desc.flags | WindowFlags::AcceptFileDrops;
			_window = WindowSystem::Create(desc);
			ASSERT_TRUE(_window.IsValid());
			_source.paths = {L"C:\\Art\\one.png", L"C:\\Art\\za\u017c\u00f3\u0142\u0107.png"};
			for (int tries = 0; tries < 1000 && !DropTargetOf(_window); ++tries) {
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			_target = DropTargetOf(_window);
			ASSERT_NE(_target, nullptr);
		}

		POINTL Screen(i32 x, i32 y) const {
			const Vec2I screen = _window->ClientToScreen({x, y});
			return {screen.x, screen.y};
		}

		DWORD Enter(i32 x, i32 y, DWORD allowed = ALL_EFFECTS) {
			_target->DragEnter(&_source, MK_LBUTTON, Screen(x, y), &allowed);
			return allowed;
		}
		DWORD Over(i32 x, i32 y, DWORD allowed = ALL_EFFECTS) {
			_target->DragOver(MK_LBUTTON, Screen(x, y), &allowed);
			return allowed;
		}
		DWORD EnterUntilAnswered(DWORD allowed = ALL_EFFECTS) {
			DWORD answer = Enter(20, 30, allowed);
			for (; answer == DROPEFFECT_NONE && _lateAnswers < 20; ++_lateAnswers) {
				_target->DragLeave();
				answer = Enter(20, 30, allowed);
			}
			return answer;
		}
		DWORD OverUntil(DWORD expected, i32 x, i32 y) {
			DWORD answer = Over(x, y);
			for (int tries = 0; tries < 1000 && answer != expected; ++tries) {
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
				answer = Over(x, y);
			}
			return answer;
		}
		DWORD Drop(i32 x, i32 y, DWORD allowed = ALL_EFFECTS) {
			_target->Drop(&_source, 0, Screen(x, y), &allowed);
			return allowed;
		}

		template <typename TDrag>
		static void PumpWhile(TDrag&& drag) {
			std::atomic<bool> done{false};
			std::thread source([&] {
				drag();
				done = true;
			});
			while (!done) {
				WindowSystem::PumpEvents();
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			source.join();
			WindowSystem::PumpEvents();
		}

		static void WaitAFewFrames() { std::this_thread::sleep_for(std::chrono::milliseconds(60)); }

		Handle<Window> _window;
		FileSource _source;
		IDropTarget* _target = nullptr;
		u32 _lateAnswers = 0;
	};

} // namespace

TEST_F(WindowsFileDragTest, OnlyFlaggedWindowsTakeFiles) {
	Handle<Window> plain = WindowSystem::Create(WindowTestSupport::HiddenDesc());
	WindowDesc desc = WindowTestSupport::HiddenDesc();
	desc.flags = desc.flags | WindowFlags::AcceptFileDrops;
	Handle<Window> later = WindowSystem::Create(desc);
	for (int tries = 0; tries < 1000 && !DropTargetOf(later); ++tries) {
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	EXPECT_NE(DropTargetOf(later), nullptr);
	EXPECT_EQ(DropTargetOf(plain), nullptr);
}

TEST_F(WindowsFileDragTest, SourceHearsGamesAnswer) {
	Listener listener;
	listener.refuseFromX = 100;
	DWORD entered = 0;
	DWORD refused = 0;
	DWORD acceptedAgain = 0;
	DWORD dropped = 0;
	PumpWhile([&] {
		entered = EnterUntilAnswered();
		refused = OverUntil(DROPEFFECT_NONE, 150, 30);
		acceptedAgain = OverUntil(DROPEFFECT_COPY, 40, 50);
		dropped = Drop(41, 51);
	});
	EXPECT_EQ(entered, static_cast<DWORD>(DROPEFFECT_COPY));
	EXPECT_EQ(refused, static_cast<DWORD>(DROPEFFECT_NONE));
	EXPECT_EQ(acceptedAgain, static_cast<DWORD>(DROPEFFECT_COPY));
	EXPECT_EQ(dropped, static_cast<DWORD>(DROPEFFECT_COPY));
	const std::vector<str> paths{"C:/Art/one.png", "C:/Art/za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87.png"};
	EXPECT_EQ(listener.First(), "enter 20,30 " + FileDragTestSupport::Join(paths));
	EXPECT_EQ(listener.Last(), "drop 41,51 " + FileDragTestSupport::Join(paths));
	EXPECT_EQ(listener.drops, 1u);
	EXPECT_LE(listener.leaves, _lateAnswers);
}

TEST_F(WindowsFileDragTest, SourceNeverMovesItsFiles) {
	Listener listener;
	DWORD linked = 0;
	DWORD movedOnly = 0;
	PumpWhile([&] {
		linked = EnterUntilAnswered(DROPEFFECT_LINK | DROPEFFECT_MOVE);
		_target->DragLeave();
		movedOnly = Enter(20, 30, DROPEFFECT_MOVE);
		_target->DragLeave();
	});
	EXPECT_EQ(linked, static_cast<DWORD>(DROPEFFECT_LINK));
	EXPECT_EQ(movedOnly, static_cast<DWORD>(DROPEFFECT_NONE));
	EXPECT_GT(listener.leaves, 0u);
	EXPECT_LE(listener.leaves, 1u + _lateAnswers);
}

TEST_F(WindowsFileDragTest, StuckGameNeverBlocksSource) {
	Listener listener;
	const auto start = std::chrono::steady_clock::now();
	EXPECT_EQ(Enter(20, 30), static_cast<DWORD>(DROPEFFECT_NONE));
	EXPECT_EQ(Over(21, 31), static_cast<DWORD>(DROPEFFECT_NONE));
	EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(2));
	EXPECT_EQ(listener.hovers, 0u);

	WindowSystem::PumpEvents();
	EXPECT_EQ(listener.point, (Vec2I{21, 31}));
	EXPECT_EQ(Over(21, 31), static_cast<DWORD>(DROPEFFECT_COPY));
	_target->DragLeave();
	WindowSystem::PumpEvents();
	EXPECT_EQ(listener.leaves, 1u);
}

TEST_F(WindowsFileDragTest, NamesMayComeAtTheDrop) {
	Listener listener;
	_source.readable = false;
	PumpWhile([&] {
		EnterUntilAnswered();
		_source.readable = true;
		Drop(20, 30);
	});
	EXPECT_EQ(listener.drops, 1u);
	EXPECT_EQ(listener.paths.size(), 2u);
}

TEST_F(WindowsFileDragTest, OtherDataIsNotOffered) {
	Listener listener;
	_source.offered = false;
	DWORD entered = 0;
	PumpWhile([&] {
		entered = Enter(20, 30);
		Over(25, 35);
		WaitAFewFrames();
		_target->DragLeave();
	});
	EXPECT_EQ(entered, static_cast<DWORD>(DROPEFFECT_NONE));
	EXPECT_EQ(listener.hovers, 0u);
	EXPECT_EQ(listener.leaves, 0u);
}

TEST_F(WindowsFileDragTest, WaitingGameWakesForDrags) {
	Listener listener;
	WindowSystem::PumpEvents();
	std::thread source([&] {
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		Enter(20, 30);
	});
	const auto start = std::chrono::steady_clock::now();
	for (int waits = 0; waits < 20 && listener.hovers == 0; ++waits) {
		WindowSystem::WaitEvents(10.0);
	}
	EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5));
	EXPECT_GT(listener.hovers, 0u);
	source.join();
}
