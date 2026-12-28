/******************************************************************************\
 *
 * Copyright (c) 2013
 *
 * Author(s):
 *  David Flamand
 *
 * Description:
 *  Module for interacting with console, no dependency to ncurses for
 *  increased portability with various handheld devices and dev boards,
 *  compatible with ANSI terminal.
 *  For best results stderr should be redirected to file or /dev/null
 *
 * Currently defined Keys:
 *  SPACEBAR  switch between signal info and service info
 *  F         display both signal info and service info
 *  N         toggle no display
 *  1 2 3 4   audio service selection
 *  CTRL-C Q  quit
 *
 ******************************************************************************
 *
 * This program is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License as published by the Free Software
 * Foundation; either version 2 of the License, or (at your option) any later
 * version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more
 * details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program; if not, write to the Free Software Foundation, Inc.,
 * 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
 *
\******************************************************************************/

#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <cerrno>
#include <cstdio>
#include "ConsoleIO.h"
#include "../datadecoding/Journaline.h"
using namespace std;

namespace {
void write_all(int fd, const char* data, size_t size)
{
	while (size > 0)
	{
		const ssize_t written = write(fd, data, size);
		if (written > 0)
		{
			data += written;
			size -= static_cast<size_t>(written);
		}
		else if (written < 0 && errno == EINTR)
			continue;
		else
			break;
	}
}

void write_console_buffer(int fd, bool ansi, const char* data, size_t size)
{
	if (ansi)
	{
		write_all(fd, data, size);
		return;
	}

	/* Logs and test harnesses do not want terminal cursor-control sequences.
	 * Strip CSI escapes while retaining the complete status snapshot. */
	char plain[4096];
	size_t output_size = 0;
	for (size_t i = 0; i < size && output_size < sizeof(plain); ++i)
	{
		if (static_cast<unsigned char>(data[i]) == 0x1b &&
			i + 1 < size && data[i + 1] == '[')
		{
			i += 2;
			while (i < size)
			{
				const unsigned char ch = static_cast<unsigned char>(data[i]);
				if (ch >= 0x40 && ch <= 0x7e)
					break;
				++i;
			}
			continue;
		}
		plain[output_size++] = data[i];
	}
	write_all(fd, plain, output_size);
	if (output_size == 0 || plain[output_size - 1] != '\n')
		write_all(fd, "\n", 1);
}

string console_text(const string& input, size_t max_bytes)
{
	string output;
	output.reserve(input.size() < max_bytes ? input.size() : max_bytes);
	for (unsigned char ch : input)
	{
		if (output.size() >= max_bytes)
			break;
		if (ch == '\n' || ch == '\r' || ch == '\t')
			output += ' ';
		else if (ch >= 0x20 && ch != 0x7f)
			output += static_cast<char>(ch);
	}
	return output;
}

const char* data_app_name(CDataDecoder::EAppType type)
{
	switch (type)
	{
	case CDataDecoder::AT_MOTSLIDESHOW: return "MOT slideshow";
	case CDataDecoder::AT_JOURNALINE: return "Journaline";
	case CDataDecoder::AT_EPG: return "EPG";
	case CDataDecoder::AT_EXPERIMENTAL: return "experimental";
	case CDataDecoder::AT_NOT_SUP: return "waiting for signalling";
	default: return "non-Journaline data";
	}
}
}


/* defines ANSI escape code */
#define HIDECUR "\e[?25l"
#define SHOWCUR "\e[?25h"
#define HOME "\e[H"
#define CLEAR "\e[2J"
#define CLREND "\e[J"
#define CL "\e[K" /* Clear Line */
#define NL CL "\n" /* New Line */

/* defines console output operation */
#define cinit() do { screen_ptr=screen; screen_size=sizeof(screen); } while(0)
#define cprintf(...) do { \
	if (screen_size > 1) { \
		int ret = snprintf(screen_ptr, (size_t)screen_size, __VA_ARGS__); \
		if (ret > 0) { \
			int used = ret < screen_size ? ret : screen_size - 1; \
			screen_ptr += used; \
			screen_size -= used; \
		} \
	} \
} while(0)
#define cflush() write_console_buffer(tty, tty_interactive, screen, sizeof(screen)-screen_size)
#define cwrite(text) write_all(tty, text "", sizeof(text "")-1)

/* device for accessing the tty */
#define TTY_DEVICE "/dev/tty"

/* misc defines */
#define MODE_SCREEN 0x01
#define MODE_BOTH 0x02
#define MODE_NO_DISPLAY 0x04

#define REPLACE_CHAR(str, from, to) \
	for (size_t pos=0;;) { \
		pos = str.find(from, pos); \
		if (pos == string::npos) break; \
		str.replace(pos, 1, to ""); \
		pos += sizeof(to "")-1; \
	}
#define REPLACE_STR(str, from, to) \
	for (size_t pos=0;;) { \
		pos = str.find(from "", pos); \
		if (pos == string::npos) break; \
		str.replace(pos, sizeof(from "")-1, to ""); \
		pos += sizeof(to "")-1; \
	}

#define MINIMUM_IF_LEVEL -200.0

#define NA "---"


/* Implementation *************************************************************/

CDRMReceiver* CConsoleIO::pDRMReceiver;
unsigned long long CConsoleIO::time;
int CConsoleIO::mode;
int CConsoleIO::tty;
int CConsoleIO::input_fd;
int CConsoleIO::tty_setup;
bool CConsoleIO::tty_owned;
bool CConsoleIO::tty_interactive;
char CConsoleIO::screen[4096];
char* CConsoleIO::screen_ptr;
int CConsoleIO::screen_size;
sigset_t CConsoleIO::sigset;
struct termios CConsoleIO::old_tio;


void
CConsoleIO::Enter(CDRMReceiver* pDRMReceiver)
{
	CConsoleIO::pDRMReceiver = pDRMReceiver;
	time = 0;
	mode = 0;
	tty = -1;
	input_fd = -1;
	tty_setup = -1;
	tty_owned = false;
	tty_interactive = false;

	/* Signals to ignore */
	struct sigaction sigact;
	sigact.sa_handler = SIG_IGN;
	sigemptyset(&sigact.sa_mask);
	sigact.sa_flags = 0;
	sigaction(SIGPIPE, &sigact, nullptr);
	sigaction(SIGUSR1, &sigact, nullptr);
	sigaction(SIGUSR2, &sigact, nullptr);

	/* Signals to block */
	sigemptyset(&sigset);
	sigaddset(&sigset, SIGINT);
	sigaddset(&sigset, SIGHUP);
	sigaddset(&sigset, SIGTERM);
	sigaddset(&sigset, SIGQUIT);
	pthread_sigmask(SIG_SETMASK, &sigset, nullptr);

#ifdef DREAM_SPLIT_OFDM_HOST
	/* The split sender is an unattended radio frontend. ConsoleIO normally
	 * bypasses stdout/stderr and opens /dev/tty directly, so shell redirection
	 * cannot suppress its multi-line redraw. Avoid opening the terminal at all;
	 * transport diagnostics continue to use stderr. */
	tty = -1;
	return;
#endif

	/* TTY opening */
	tty = open(TTY_DEVICE, O_RDWR | O_NONBLOCK);
	if (tty != -1)
	{
		tty_owned = true;
		tty_interactive = true;
		input_fd = tty;
		if (!tcgetattr(input_fd, &old_tio))
		{
			struct termios tio = old_tio;
			tio.c_lflag &= ~(ECHO|ICANON);
			tty_setup = tcsetattr(input_fd, TCSANOW, &tio);
		}
		cwrite(HIDECUR CLEAR HOME);
	}
	else
	{
		/* Launchers, CI, redirected shells, and macOS app bundles may provide
		 * valid stdio descriptors without assigning a controlling /dev/tty.
		 * The old code silently disabled all receiver status in that case. */
		if (isatty(STDERR_FILENO))
			tty = STDERR_FILENO;
		else if (fcntl(STDOUT_FILENO, F_GETFL) != -1)
			tty = STDOUT_FILENO;
		else
			tty = STDERR_FILENO;
		tty_interactive = isatty(tty);

		if (isatty(STDIN_FILENO))
		{
			input_fd = STDIN_FILENO;
			if (!tcgetattr(input_fd, &old_tio))
			{
				struct termios tio = old_tio;
				tio.c_lflag &= ~(ECHO|ICANON);
				tty_setup = tcsetattr(input_fd, TCSANOW, &tio);
			}
		}
		if (tty_interactive)
			cwrite(HIDECUR CLEAR HOME);
	}
}

void
CConsoleIO::Leave()
{
	if (tty != -1)
	{
		if (tty_interactive)
			cwrite(CLEAR HOME SHOWCUR);
		if (!tty_setup && input_fd != -1)
			tcsetattr(input_fd, TCSANOW, &old_tio);
		if (tty_owned)
			close(tty);
		tty = -1;
		input_fd = -1;
	}
}

ERunState
CConsoleIO::Update()
{
	/* Check for pending signals */
	if (!sigpending(&sigset)) {
		if (sigismember(&sigset, SIGINT) ||
			sigismember(&sigset, SIGHUP) ||
			sigismember(&sigset, SIGTERM) ||
			sigismember(&sigset, SIGQUIT)) {
			return STOP_REQUESTED;
		}
	}

	/* No output destination (only the split sender intentionally uses this). */
	if (tty < 0)
		return RUNNING;

	CParameter& Parameters = *pDRMReceiver->GetParameters();
	int selectedData = Parameters.GetCurSelDataService();
	if (Parameters.iNumDataService > 0 &&
		Parameters.Service[selectedData].DataParam.iStreamID == STREAM_ID_NOT_USED)
	{
		for (int i = 0; i < MAX_NUM_SERVICES; ++i)
		{
			if (Parameters.Service[i].IsActive() &&
				Parameters.Service[i].DataParam.iStreamID != STREAM_ID_NOT_USED)
			{
				Parameters.SetCurSelDataService(i);
				break;
			}
		}
	}
	cinit();

	/* Read key input */
	for (; input_fd >= 0;)
	{
		unsigned char buffer[1];
		int ret = read(input_fd, buffer, sizeof(buffer));
		if (ret != sizeof(buffer))
			break;
		int key = buffer[0];
		if (key == '\3' /* Control-C */ || key == 'q' || key == 'Q')
		{
			return STOP_REQUESTED;
		}
		if (key == ' ')
		{
			if (mode & MODE_NO_DISPLAY)
				mode ^= MODE_NO_DISPLAY;
			else
				if (mode & MODE_BOTH)
					mode ^= MODE_BOTH;
				else
					mode = mode ^ MODE_SCREEN;
			cprintf(CLEAR);
			time = 0;
		}
		if (key >= '1' && key <= '4')
		{
			Parameters.SetCurSelAudioService(key - '1');
		}
		if (key == 'n' || key == 'N')
		{
			mode ^= MODE_NO_DISPLAY;
			cwrite(CLEAR HOME);
			time = 0;
		}
		if (key == 'f' || key == 'F')
		{
			mode ^= MODE_BOTH;
			cwrite(CLEAR);
			time = 0;
		}
	}

	if (mode & MODE_NO_DISPLAY)
		return RUNNING;

	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) == -1)
		return RUNNING;
	unsigned long long curtime = (unsigned long long)ts.tv_sec*1000 + (unsigned long long)ts.tv_nsec/1000000;
	if ((curtime - time) < GUI_CONTROL_UPDATE_TIME)
		return RUNNING;
	time = curtime;

    char msc = ETypeRxStatus2char(Parameters.ReceiveStatus.SLAudio.GetStatus());
    char sdc = ETypeRxStatus2char(Parameters.ReceiveStatus.SDC.GetStatus());
    char fac = ETypeRxStatus2char(Parameters.ReceiveStatus.FAC.GetStatus());
    char time = ETypeRxStatus2char(Parameters.ReceiveStatus.TSync.GetStatus());
    char frame = ETypeRxStatus2char(Parameters.ReceiveStatus.FSync.GetStatus());
    ETypeRxStatus soundCardStatusI = Parameters.ReceiveStatus.InterfaceI.GetStatus(); /* Input */
    ETypeRxStatus soundCardStatusO = Parameters.ReceiveStatus.InterfaceO.GetStatus(); /* Output */
    char inter = ETypeRxStatus2char(soundCardStatusO == NOT_PRESENT ||
		(soundCardStatusI != NOT_PRESENT && soundCardStatusI != RX_OK) ? soundCardStatusI : soundCardStatusO);
	cprintf(HOME "        IO:%c  Time:%c  Frame:%c  FAC:%c  SDC:%c  MSC:%c" NL, inter, time, frame, fac, sdc, msc);

	_REAL rIFLevel = Parameters.GetIFSignalLevel();
	if (rIFLevel > MINIMUM_IF_LEVEL)
		cprintf("                   IF Level: %.1f dB" NL, rIFLevel);
	else
		cprintf("                   IF Level: " NA NL);

	if (!(mode & MODE_SCREEN) || mode & MODE_BOTH)
	{
		int signal = pDRMReceiver->GetAcquiState() == AS_WITH_SIGNAL;
		if (signal)
		{
			_REAL rSNR = Parameters.GetSNR();
			cprintf("                        SNR: %.1f dB" NL, rSNR);

			_REAL rWMERMSC = Parameters.rWMERMSC;
			_REAL rMER = Parameters.rMER;
			cprintf("         MSC WMER / MSC MER: %.1f dB / %.1f dB" NL, rWMERMSC, rMER);

			_REAL rDCFreq = Parameters.GetDCFrequency();
			cprintf(" DC Frequency of DRM Signal: %.2f Hz" NL, rDCFreq);

		    _REAL rCurSamROffs = Parameters.rResampleOffset;
			int iCurSamROffsPPM = (int)(rCurSamROffs / Parameters.GetSigSampleRate() * 1e6);
			cprintf("    Sample Frequency Offset: %.2f Hz (%i ppm)" NL, rCurSamROffs, iCurSamROffsPPM);

			_REAL rSigma = Parameters.rSigmaEstimate;
			_REAL rMinDelay = Parameters.rMinDelay;
			if (rSigma >= 0.0)
			cprintf("            Doppler / Delay: %.2f Hz / %.2f ms" NL, rSigma, rMinDelay);
			else
			cprintf("            Doppler / Delay: " NA NL);

			const char *strRob;
			switch (Parameters.GetWaveMode()) {
			case RM_ROBUSTNESS_MODE_A: strRob = "A"; break;
			case RM_ROBUSTNESS_MODE_B: strRob = "B"; break;
			case RM_ROBUSTNESS_MODE_C: strRob = "C"; break;
			case RM_ROBUSTNESS_MODE_D: strRob = "D"; break;
			default:                   strRob = "?"; }
			const char *strOcc;
			switch (Parameters.GetSpectrumOccup()) {
			case SO_0: strOcc = "4.5 kHz"; break;
			case SO_1: strOcc = "5 kHz";   break;
			case SO_2: strOcc = "9 kHz";   break;
	 		case SO_3: strOcc = "10 kHz";  break;
			case SO_4: strOcc = "18 kHz";  break;
			case SO_5: strOcc = "20 kHz";  break;
			default:   strOcc = "?";       }
			cprintf("       DRM Mode / Bandwidth: %s / %s" NL, strRob, strOcc);

			const char *strInter;
		    switch (Parameters.eSymbolInterlMode) {
		    case CParameter::SI_LONG:  strInter = "2 s";    break;
		    case CParameter::SI_SHORT: strInter = "400 ms"; break;
		    default:                   strInter = "?";      }
			cprintf("          Interleaver Depth: %s" NL, strInter);

			const char *strSDC;
			switch (Parameters.eSDCCodingScheme) {
			case CS_1_SM: strSDC = "4-QAM";  break;
			case CS_2_SM: strSDC = "16-QAM"; break;
			default:      strSDC = "?";      }
			const char *strMSC;
			switch (Parameters.eMSCCodingScheme) {
			case CS_2_SM:    strMSC = "SM 16-QAM";    break;
			case CS_3_SM:    strMSC = "SM 64-QAM";    break;
			case CS_3_HMSYM: strMSC = "HMsym 64-QAM"; break;
			case CS_3_HMMIX: strMSC = "HMmix 64-QAM"; break;
			default:         strMSC = "?";            }
			cprintf("             SDC / MSC Mode: %s / %s" NL, strSDC, strMSC);

			int iPartB = Parameters.MSCPrLe.iPartB;
			int iPartA = Parameters.MSCPrLe.iPartA;
			cprintf("        Prot. Level (B / A): %i / %i" NL, iPartB, iPartA);

			int iNumAudio = Parameters.iNumAudioService;
			int iNumData = Parameters.iNumDataService;
			cprintf("         Number of Services: Audio: %i / Data: %i" NL, (int)iNumAudio, (int)iNumData);

			int iYear = Parameters.iYear;
			int iMonth = Parameters.iMonth;
			int iDay = Parameters.iDay;
			int iUTCHour = Parameters.iUTCHour;
			int iUTCMin = Parameters.iUTCMin;
			if (iYear==0 && iMonth==0 && iDay==0 && iUTCHour==0 && iUTCMin==0)
			cprintf("       Received time - date: Service not available" CL);
			else
			cprintf("       Received time - date: %04i-%02i-%02i %02i:%02i:00" CL, iYear, iMonth, iDay, iUTCHour, iUTCMin);

			CDataDecoder* dataDecoder = pDRMReceiver->GetDataDecoder();
			const CDataDecoder::EAppType appType = dataDecoder->GetAppType();
			if (appType == CDataDecoder::AT_JOURNALINE)
			{
				CNews news;
				dataDecoder->GetNews(0, news);
				if (news.sTitle.empty() && news.vecItem.Size() == 0)
					cprintf(NL "                Journaline: receiving root object..." CL);
				else
				{
					string title = console_text(news.sTitle, 120);
					cprintf(NL "                Journaline: %s (%i items)" NL,
						title.c_str(), news.vecItem.Size());
					const int shown = news.vecItem.Size() < 8 ? news.vecItem.Size() : 8;
					for (int i = 0; i < shown; ++i)
					{
						string item = console_text(news.vecItem[i].sText, 120);
						if (news.vecItem[i].iLink >= 0)
							cprintf("                  %i. %s -> %i" NL, i + 1,
								item.c_str(), news.vecItem[i].iLink);
						else
							cprintf("                  %i. %s" NL, i + 1, item.c_str());
					}
					if (shown < news.vecItem.Size())
						cprintf("                  ... %i more items" CL,
							news.vecItem.Size() - shown);
				}
			}
			else if (Parameters.iNumDataService > 0)
				cprintf(NL "          Data application: %s" CL,
					data_app_name(appType));

		}
		else {
			cprintf("                        SNR: " NA NL
					"         MSC WMER / MSC MER: " NA NL
					" DC Frequency of DRM Signal: " NA NL
					"    Sample Frequency Offset: " NA NL
					"            Doppler / Delay: " NA NL
					"       DRM Mode / Bandwidth: " NA NL
					"          Interleaver Depth: " NA NL
					"             SDC / MSC Mode: " NA NL
					"        Prot. Level (B / A): " NA NL
					"         Number of Services: " NA NL
					"       Received time - date: " NA CL);
		}
	}
	if (mode & MODE_SCREEN || mode & MODE_BOTH)
	{
		if (mode & MODE_BOTH)
			cprintf(NL);
		cprintf(NL "Service:" NL);
		const char* strTextMessage = nullptr;
		int iCurAudService = Parameters.GetCurSelAudioService();
		for (int i = 0; i < MAX_NUM_SERVICES; i++)
		{
			CService service = Parameters.Service[i];
			if (service.IsActive())
			{
				const char *strLabel = service.strLabel.c_str();
				int ID = service.iServiceID;
				bool audio = service.eAudDataFlag == CService::SF_AUDIO;
				cprintf("%c%i | %X | %s ", i==iCurAudService ? '>' : ' ', i+1, ID, strLabel);
				_REAL rBitRate = Parameters.GetBitRateKbps(i, !audio);
				_REAL rPartABLenRat = Parameters.PartABLenRatio(i);
		        if (rPartABLenRat != (_REAL) 0.0)
					cprintf("| UEP (%.1f%%) |", rPartABLenRat * 100);
		        else
					cprintf("| EEP |");
				if (rBitRate > 0.0)
					cprintf(" %s %.2f kbps", audio ? "Audio" : "Data", rBitRate);
				if (audio && service.DataParam.iStreamID != STREAM_ID_NOT_USED)
				{
					_REAL rBitRate = Parameters.GetBitRateKbps(i, true);
					cprintf(" + Data %.2f kbps", rBitRate);
				}
				cprintf(NL);
				if (i == iCurAudService)
					strTextMessage = service.AudioParam.strTextMessage.c_str();
			}
			else
				cprintf(" %i" NL, i+1);
		}
		if (strTextMessage != nullptr)
		{
			string msg(strTextMessage);
			REPLACE_STR(msg, "\r\n", "\r");  /* Windows CR-LF */
			REPLACE_CHAR(msg, '\n', "\r");   /* New Line */
			REPLACE_CHAR(msg, '\f', "\r");   /* Form Feed */
			REPLACE_CHAR(msg, '\v', "\r");   /* Vertical Tab */
			REPLACE_CHAR(msg, '\t', "    "); /* Horizontal Tab */
			REPLACE_CHAR(msg, '\r', NL);     /* Carriage Return */
			cprintf(NL "%s", msg.c_str());
		}
	}
	cprintf(CLREND HOME);
	cflush();
	return RUNNING;
}

char
CConsoleIO::ETypeRxStatus2char(ETypeRxStatus eTypeRxStatus)
{
	switch (eTypeRxStatus) {
	case CRC_ERROR:  return 'X';
	case DATA_ERROR: return '*';
	case RX_OK:      return 'O';
	default:         return ' '; }
}
