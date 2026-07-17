#include "SMTCAdapter.h"

#include <atomic>
#include <functional>
#include <string>
#include <winrt/Windows.Media.Playback.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/windows.foundation.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Storage.h>
#include <iostream>

// C++/WinRT's runtime imports (WINRT_IMPL_RoGetActivationFactory,
// WINRT_IMPL_RoOriginateLanguageException, ...) resolve from the WindowsApp.lib
// umbrella library; the .vcxproj only links the default desktop libs, so pull
// it in here (LNK2001 on CI otherwise).
#pragma comment(lib, "windowsapp")

using namespace winrt;
using namespace Windows::Media;
using namespace Windows::Media::Playback;
using namespace Windows::Foundation::Collections;
using namespace Windows::Foundation;
using namespace Windows::Storage::Streams;
using namespace Windows::Storage;

// The SMTC handle is only valid while its parent MediaPlayer is alive, so the
// player must live for the whole process. It used to be a local inside init(),
// which destroyed it on return and left `smtc` dangling — every later call
// access-violated (Sentry SIMPMUSIC-DESKTOP-7).
static MediaPlayer mediaPlayer = nullptr;
static SystemMediaTransportControls smtc = nullptr;
static SystemMediaTransportControlsDisplayUpdater updater = nullptr;

static std::function<void()> onPlay = []() {};
static std::function<void()> onPause = []() {};
static std::function<void()> onStop = []() {};
static std::function<void()> onNext = []() {};
static std::function<void()> onPrevoius = []() {};

static std::function<void(long long)> onSeek = [](long long pos) {};

static std::function<void(double)> onRateChanged = [](double rate) {};
static std::function<void(bool)> onShuffleChanged = [](bool shuffle) {};
static std::function<void(unsigned int)> onLoopChanged = [](unsigned int loop) {};

static long long start = 0;
static long long end = 0;
static long long seekStart = 0;
static long long seekEnd = 0;

winrt::event_token button_revoker;
winrt::event_token repeat_revoker;
winrt::event_token rate_revoker;
winrt::event_token shuffle_revoker;
winrt::event_token position_revoker;

// C++ exceptions must never cross the C ABI into JNA: on Windows they unwind
// as SEH and JNA rethrows them in the JVM as fatal "Invalid memory access"
// Errors. Every export is therefore guarded — when the SMTC is unavailable or
// a WinRT call fails, setters no-op and getters return a safe default.
#define SMTC_GUARD_VOID if (smtc == nullptr) return; try {
#define SMTC_GUARD(def) if (smtc == nullptr) return (def); try {
#define SMTC_UNGUARD } catch (...) {}
#define SMTC_UNGUARD_RET(def) } catch (...) { return (def); }

SMTC_API void init()
{
	try {
		try {
			winrt::init_apartment();
		}
		catch (const winrt::hresult_error& e) {
			// RPC_E_CHANGED_MODE: the calling thread already has a COM apartment
			// with a different mode (AWT initializes STA on its EventQueue
			// thread). WinRT still works on such a thread, so treat it as
			// success instead of failing init.
			constexpr int32_t rpcChangedMode = static_cast<int32_t>(0x80010106);
			if (e.code() != rpcChangedMode) {
				throw;
			}
		}

		mediaPlayer = MediaPlayer();
		smtc = mediaPlayer.SystemMediaTransportControls();
		//updater = smtc.DisplayUpdater();
		mediaPlayer.CommandManager().IsEnabled(false);

		smtc.IsPlayEnabled(true);
		smtc.IsPauseEnabled(true);
		//smtc.IsStopEnabled(true);
		smtc.PlaybackStatus(MediaPlaybackStatus::Closed);

		// Handler bodies run on WinRT threadpool threads; an exception escaping
		// them kills the process, so each one is wrapped too.
		button_revoker = smtc.ButtonPressed([](SystemMediaTransportControls, SystemMediaTransportControlsButtonPressedEventArgs args) {
			try {
				switch (args.Button())
				{
				case SystemMediaTransportControlsButton::Play:
					onPlay();
					break;
				case SystemMediaTransportControlsButton::Pause:
					onPause();
					break;
				case SystemMediaTransportControlsButton::Stop:
					onStop();
					break;
				case SystemMediaTransportControlsButton::Next:
					onNext();
					break;
				case SystemMediaTransportControlsButton::Previous:
					onPrevoius();
					break;
				default:
					onStop();
					break;
				}
			}
			catch (...) {}
		});

		repeat_revoker = smtc.AutoRepeatModeChangeRequested(
			[](SystemMediaTransportControls, AutoRepeatModeChangeRequestedEventArgs args) {
				try {
					switch (args.RequestedAutoRepeatMode())
					{
					case MediaPlaybackAutoRepeatMode::None:
						onLoopChanged(0);
						break;
					case MediaPlaybackAutoRepeatMode::Track:
						onLoopChanged(1);
						break;
					case MediaPlaybackAutoRepeatMode::List:
						onLoopChanged(2);
						break;
					}
				}
				catch (...) {}
			}
		);

		rate_revoker = smtc.PlaybackRateChangeRequested(
			[](SystemMediaTransportControls, PlaybackRateChangeRequestedEventArgs args) {
				try {
					onRateChanged(args.RequestedPlaybackRate());
				}
				catch (...) {}
			}
		);

		shuffle_revoker = smtc.ShuffleEnabledChangeRequested(
			[](SystemMediaTransportControls, ShuffleEnabledChangeRequestedEventArgs args) {
				try {
					onShuffleChanged(args.RequestedShuffleEnabled());
				}
				catch (...) {}
			}
		);

		position_revoker = smtc.PlaybackPositionChangeRequested([](SystemMediaTransportControls, PlaybackPositionChangeRequestedEventArgs args) {
			try {
				onSeek(std::chrono::duration_cast<std::chrono::milliseconds>(args.RequestedPlaybackPosition()).count());
			}
			catch (...) {}
			}
		);
	}
	catch (...) {
		// Leave the adapter disabled: `smtc` stays null and every export
		// becomes a no-op instead of crashing the JVM.
		smtc = nullptr;
		mediaPlayer = nullptr;
	}
}

SMTC_API void setOnPlay(void(*onplay)())
{
	onPlay = onplay;
}

SMTC_API void setOnPause(void(*onpause)())
{
	onPause = onpause;
}

SMTC_API void setOnStop(void(*onstop)())
{
	onStop = onstop;
}

SMTC_API void setOnNext(void(*onnext)())
{
	onNext = onnext;
}

SMTC_API void setOnPrevious(void(*onprevious)())
{
	onPrevoius = onprevious;
}

SMTC_API void setOnSeek(void(*onseek)(long long))
{
	onSeek = onseek;
}

SMTC_API void setOnRateChanged(void(*onrate)(double))
{
	onRateChanged = onrate;
}

SMTC_API void setOnShuffleChanged(void(*onshuffle)(bool))
{
	onShuffleChanged = onshuffle;
}

SMTC_API void setOnLoopChanged(void(*onloop)(unsigned int))
{
	onLoopChanged = onloop;
}

SMTC_API void revokeCallbacks() {
	SMTC_GUARD_VOID
	smtc.ButtonPressed(button_revoker);
	smtc.AutoRepeatModeChangeRequested(repeat_revoker);
	smtc.PlaybackRateChangeRequested(rate_revoker);
	smtc.ShuffleEnabledChangeRequested(shuffle_revoker);
	smtc.PlaybackPositionChangeRequested(position_revoker);
	SMTC_UNGUARD
}

SMTC_API bool getEnabled()
{
	SMTC_GUARD(false)
	return smtc.IsEnabled();
	SMTC_UNGUARD_RET(false)
}

SMTC_API void setEnabled(bool enabled)
{
	SMTC_GUARD_VOID
	smtc.IsEnabled(enabled);
	SMTC_UNGUARD
}

SMTC_API bool getNextEnabled()
{
	SMTC_GUARD(false)
	return smtc.IsNextEnabled();
	SMTC_UNGUARD_RET(false)
}

SMTC_API void setNextEnabled(bool enabled)
{
	SMTC_GUARD_VOID
	smtc.IsNextEnabled(enabled);
	SMTC_UNGUARD
}

SMTC_API bool getPreviousEnabled()
{
	SMTC_GUARD(false)
	return smtc.IsPreviousEnabled();
	SMTC_UNGUARD_RET(false)
}

SMTC_API void setPreviousEnabled(bool enabled)
{
	SMTC_GUARD_VOID
	smtc.IsPreviousEnabled(enabled);
	SMTC_UNGUARD
}

SMTC_API bool getPlayEnabled()
{
	SMTC_GUARD(false)
	return smtc.IsPlayEnabled();
	SMTC_UNGUARD_RET(false)
}

SMTC_API void setPlayEnabled(bool enabled)
{
	SMTC_GUARD_VOID
	smtc.IsPlayEnabled(enabled);
	SMTC_UNGUARD
}

SMTC_API bool getPauseEnabled()
{
	SMTC_GUARD(false)
	return smtc.IsPauseEnabled();
	SMTC_UNGUARD_RET(false)
}

SMTC_API void setPauseEnabled(bool enabled)
{
	SMTC_GUARD_VOID
	smtc.IsPauseEnabled(enabled);
	SMTC_UNGUARD
}

SMTC_API bool getStopEnabled()
{
	SMTC_GUARD(false)
	return smtc.IsStopEnabled();
	SMTC_UNGUARD_RET(false)
}

SMTC_API void setStopEnabled(bool enabled)
{
	SMTC_GUARD_VOID
	smtc.IsStopEnabled(enabled);
	SMTC_UNGUARD
}

SMTC_API double getRate()
{
	SMTC_GUARD(1.0)
	return smtc.PlaybackRate();
	SMTC_UNGUARD_RET(1.0)
}

SMTC_API void setRate(double rate)
{
	SMTC_GUARD_VOID
	smtc.PlaybackRate(rate);
	SMTC_UNGUARD
}

SMTC_API bool getShuffle()
{
	SMTC_GUARD(false)
	return smtc.ShuffleEnabled();
	SMTC_UNGUARD_RET(false)
}

SMTC_API void setShuffle(bool shuffle)
{
	SMTC_GUARD_VOID
	smtc.ShuffleEnabled(shuffle);
	SMTC_UNGUARD
}

SMTC_API unsigned int getLoop()
{
	SMTC_GUARD(0)
	switch (smtc.AutoRepeatMode())
	{
	case MediaPlaybackAutoRepeatMode::None:
		return 0;
	case MediaPlaybackAutoRepeatMode::Track:
		return 1;
	case MediaPlaybackAutoRepeatMode::List:
		return 2;
	default:
		return 0;
	}
	SMTC_UNGUARD_RET(0)
}

SMTC_API void setLoop(unsigned int loop)
{
	SMTC_GUARD_VOID
	switch (loop)
	{
	case 0:
		smtc.AutoRepeatMode(MediaPlaybackAutoRepeatMode::None);
		break;
	case 1:
		smtc.AutoRepeatMode(MediaPlaybackAutoRepeatMode::Track);
		break;
	case 2:
		smtc.AutoRepeatMode(MediaPlaybackAutoRepeatMode::List);
		break;
	}
	SMTC_UNGUARD
}

SMTC_API unsigned int getPlaybackState()
{
	SMTC_GUARD(0)
	switch (smtc.PlaybackStatus())
	{
	case MediaPlaybackStatus::Closed:
		return 0;
		break;
	case MediaPlaybackStatus::Paused:
		return 1;
		break;
	case MediaPlaybackStatus::Stopped:
		return 2;
		break;
	case MediaPlaybackStatus::Playing:
		return 3;
		break;
	case MediaPlaybackStatus::Changing:
		return 4;
		break;
	default:
		return 0;
		break;
	}
	SMTC_UNGUARD_RET(0)
}

SMTC_API void setPlaybackState(unsigned int state)
{
	SMTC_GUARD_VOID
	switch (state)
	{
	case 0:
		smtc.PlaybackStatus(MediaPlaybackStatus::Closed);
		break;
	case 1:
		smtc.PlaybackStatus(MediaPlaybackStatus::Paused);
		break;
	case 2:
		smtc.PlaybackStatus(MediaPlaybackStatus::Stopped);
		break;
	case 3:
		smtc.PlaybackStatus(MediaPlaybackStatus::Playing);
		break;
	case 4:
		smtc.PlaybackStatus(MediaPlaybackStatus::Changing);
		break;
	default:
		smtc.PlaybackStatus(MediaPlaybackStatus::Stopped);
		break;
	}
	SMTC_UNGUARD
}

SMTC_API void setTimelineProperties(long long pstart, long long pend, long long pseekStart, long long pseekEnd)
{
	start = pstart;
	end = pend;
	seekStart = pseekStart;
	seekEnd = pseekEnd;

}

SMTC_API void setPosition(long long position)
{
	SMTC_GUARD_VOID
	auto properties = SystemMediaTransportControlsTimelineProperties();
	properties.StartTime(std::chrono::milliseconds(start));
	properties.EndTime(std::chrono::milliseconds(end));
	properties.MinSeekTime(std::chrono::milliseconds(seekStart));
	properties.MaxSeekTime(std::chrono::milliseconds(seekEnd));
	properties.Position(std::chrono::milliseconds(position));
	smtc.UpdateTimelineProperties(properties);
	SMTC_UNGUARD
}

SMTC_API void update()
{
	SMTC_GUARD_VOID
	updater = smtc.DisplayUpdater();
	updater.Update();
	SMTC_UNGUARD
}

SMTC_API void reset()
{
	SMTC_GUARD_VOID
	updater = smtc.DisplayUpdater();
	updater.ClearAll();
	SMTC_UNGUARD
}

SMTC_API int getMediaType()
{
	SMTC_GUARD(0)
	updater = smtc.DisplayUpdater();
	auto type = updater.Type();
	switch (type)
	{
	case winrt::Windows::Media::MediaPlaybackType::Unknown:
		return 3;
		break;
	case winrt::Windows::Media::MediaPlaybackType::Music:
		return 0;
		break;
	case winrt::Windows::Media::MediaPlaybackType::Video:
		return 1;
		break;
	case winrt::Windows::Media::MediaPlaybackType::Image:
		return 2;
		break;
	default:
		return 0;
		break;
	}
	SMTC_UNGUARD_RET(0)
}

SMTC_API void setMediaType(int type)
{
	SMTC_GUARD_VOID
	updater = smtc.DisplayUpdater();
	switch (type)
	{
	case 0:
		updater.Type(MediaPlaybackType::Music);
		break;
	case 1:
		updater.Type(MediaPlaybackType::Video);
		break;
	case 2:
		updater.Type(MediaPlaybackType::Image);
		break;
	case 3:
		updater.Type(MediaPlaybackType::Unknown);
		break;
	default:
		return;
		break;
	}
	SMTC_UNGUARD
}

// Read from the Java thread while the async completion below writes it, and
// starts out true so callers never wait before the first setThumbnail.
static std::atomic<bool> loaded{ true };

SMTC_API bool thumbnailLoaded()
{
	return loaded.load();
}


SMTC_API void setThumbnail(const wchar_t* thumbnail)
{
	if (smtc == nullptr || thumbnail == nullptr) {
		loaded = true;
		return;
	}
	try {
		updater = smtc.DisplayUpdater();
		loaded = false;
		// GetFileFromPathAsync only accepts Win32 paths ("C:\..."); older Java
		// callers passed File.toURI() ("file:/C:/...") which failed on every
		// call, so the URI form is converted here as a fallback.
		std::wstring path(thumbnail);
		if (path.rfind(L"file:", 0) == 0) {
			path.erase(0, 5);
			while (!path.empty() && path.front() == L'/') {
				path.erase(0, 1);
			}
			for (auto& ch : path) {
				if (ch == L'/') {
					ch = L'\\';
				}
			}
		}
		StorageFile::GetFileFromPathAsync(hstring(path)).Completed(
			[](const winrt::Windows::Foundation::IAsyncOperation<winrt::Windows::Storage::StorageFile> result, AsyncStatus status) {
				try {
					if (status == AsyncStatus::Completed) {
						updater.Thumbnail(RandomAccessStreamReference::CreateFromFile(result.GetResults()));
					}
				}
				catch (...) {}
				// Always release the Java-side wait, even when loading failed —
				// the old handler threw on failure (process kill) or left the
				// flag unset (infinite wait in WindowsJMTC).
				loaded = true;
			}
		);
	}
	catch (...) {
		loaded = true;
	}
}

// The `static hstring` holders below keep the returned buffer alive after the
// function returns; the previous `.Title().c_str()` pattern returned a pointer
// into a temporary that was already destroyed.
SMTC_API const wchar_t* getMusicTitle()
{
	static hstring value;
	SMTC_GUARD(L"")
	updater = smtc.DisplayUpdater();
	value = updater.MusicProperties().Title();
	return value.c_str();
	SMTC_UNGUARD_RET(L"")
}

SMTC_API void setMusicTitle(const wchar_t* title)
{
	SMTC_GUARD_VOID
	updater = smtc.DisplayUpdater();
	updater.MusicProperties().Title(hstring(title));
	SMTC_UNGUARD
}

SMTC_API const wchar_t* getMusicArtist()
{
	static hstring value;
	SMTC_GUARD(L"")
	updater = smtc.DisplayUpdater();
	value = updater.MusicProperties().Artist();
	return value.c_str();
	SMTC_UNGUARD_RET(L"")
}

SMTC_API void setMusicArtist(const wchar_t* artist)
{
	SMTC_GUARD_VOID
	updater = smtc.DisplayUpdater();
	updater.MusicProperties().Artist(hstring(artist));
	SMTC_UNGUARD
}

SMTC_API const wchar_t* getMusicAlbumTitle()
{
	static hstring value;
	SMTC_GUARD(L"")
	updater = smtc.DisplayUpdater();
	value = updater.MusicProperties().AlbumTitle();
	return value.c_str();
	SMTC_UNGUARD_RET(L"")
}

SMTC_API void setMusicAlbumTitle(const wchar_t* title)
{
	SMTC_GUARD_VOID
	updater = smtc.DisplayUpdater();
	updater.MusicProperties().AlbumTitle(hstring(title));
	SMTC_UNGUARD
}

SMTC_API const wchar_t* getMusicAlbumArtist()
{
	static hstring value;
	SMTC_GUARD(L"")
	updater = smtc.DisplayUpdater();
	value = updater.MusicProperties().AlbumArtist();
	return value.c_str();
	SMTC_UNGUARD_RET(L"")
}

SMTC_API void setMusicAlbumArtist(const wchar_t* artist)
{
	SMTC_GUARD_VOID
	updater = smtc.DisplayUpdater();
	updater.MusicProperties().AlbumArtist(hstring(artist));
	SMTC_UNGUARD
}

SMTC_API unsigned int getMusicGenresSize()
{
	SMTC_GUARD(0)
	updater = smtc.DisplayUpdater();
	IVector<hstring> genres = updater.MusicProperties().Genres();
	auto size = genres.Size();

	return size;
	SMTC_UNGUARD_RET(0)
}

SMTC_API const wchar_t* getMusicGenreAt(unsigned int i)
{
	SMTC_GUARD(L"")
	updater = smtc.DisplayUpdater();
	IVector<hstring> genres = updater.MusicProperties().Genres();
	auto size = genres.Size();

	const std::string orig = winrt::to_string(genres.GetAt(i));
	const size_t newsizew = orig.size() + 1;
	size_t convertedChars = 0;
	wchar_t* wcstring = new wchar_t[newsizew];
	mbstowcs_s(&convertedChars, wcstring, newsizew, orig.c_str(), _TRUNCATE);
	return wcstring;
	SMTC_UNGUARD_RET(L"")
}

SMTC_API void addMusicGenre(const wchar_t* genre)
{
	SMTC_GUARD_VOID
	updater = smtc.DisplayUpdater();
	updater.MusicProperties().Genres().Append(hstring(genre));
	SMTC_UNGUARD
}

SMTC_API void clearMusicGenres()
{
	SMTC_GUARD_VOID
	updater = smtc.DisplayUpdater();
	updater.MusicProperties().Genres().Clear();
	SMTC_UNGUARD
}

SMTC_API unsigned int getMusicAlbumTrackCount()
{
	SMTC_GUARD(0)
	updater = smtc.DisplayUpdater();
	return updater.MusicProperties().AlbumTrackCount();
	SMTC_UNGUARD_RET(0)
}

SMTC_API void setMusicAlbumTrackCount(unsigned int tracks)
{
	SMTC_GUARD_VOID
	updater = smtc.DisplayUpdater();
	updater.MusicProperties().AlbumTrackCount(tracks);
	SMTC_UNGUARD
}

SMTC_API unsigned int getMusicTrack()
{
	SMTC_GUARD(0)
	updater = smtc.DisplayUpdater();
	return updater.MusicProperties().TrackNumber();
	SMTC_UNGUARD_RET(0)
}

SMTC_API void setMusicTrack(unsigned int track)
{
	SMTC_GUARD_VOID
	updater = smtc.DisplayUpdater();
	updater.MusicProperties().TrackNumber(track);
	SMTC_UNGUARD
}
