/**
 * @file	net.c
 * @brief	Virtual LAN Interface
 *
 * @author	$Author: SimK $
 */

#include	<compiler.h>
#if defined(_WINDOWS)
#include	<io.h>
#else
#include	<unistd.h>
#endif
#include	<codecnv/codecnv.h>

#define TRACEOUT(a)

#if defined(SUPPORT_NET)

#include	<pccore.h>
#include	<network/net.h>
#ifdef SUPPORT_LGY98
#include	<network/lgy98.h>
#endif

#if defined(_WINDOWS)
#include <winioctl.h>
#include <tchar.h>
#include	<process.h>

#define stricmp _stricmp

#pragma warning(disable: 4996)
#pragma comment(lib, "Advapi32.lib")

#define DEVICE_PATH_FMT _T("\\\\.\\Global\\%s.tap")
 
#define TAP_CONTROL_CODE(request,method) \
  CTL_CODE (FILE_DEVICE_UNKNOWN, request, method, FILE_ANY_ACCESS)
 
#define TAP_IOCTL_SET_MEDIA_STATUS \
  TAP_CONTROL_CODE (6, METHOD_BUFFERED)

#else

// for Linux
#include <semaphore.h>
#include <pthread.h>

#include <sched.h>

#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <fcntl.h>

#include <sys/time.h>

unsigned GetTickCount();

/*
unsigned GetTickCount()
{
        struct timeval tv;
        if(gettimeofday(&tv, NULL) != 0)
                return 0;

        return (tv.tv_sec * 1000) + (tv.tv_usec / 1000);
}
*/
#if defined(USE_SLIRP) && !defined(_WINDOWS)
#include <slirp/libvdeslirp.h>
#include <sys/select.h>
#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static struct vdeslirp *g_vdeslirp = NULL;
static volatile int g_slirp_running = 0;
static pthread_t g_slirp_thread;
static const char *slirp_get_config(const char *env_name, const char *cfg_key, const char *defval)
{
    const char *v = getenv(env_name);
    if (v && *v) return v;

    /* 尝试从 ~/.config/sdlnp21kai/np21kai.cfg 读取 */
    const char *home = getenv("HOME");
    if (!home) return defval;

    char path[512];
    snprintf(path, sizeof(path), "%s/.config/sdlnp21kai/np21kai.cfg", home);
    FILE *fp = fopen(path, "r");
    if (!fp) return defval;

    static char val[256]; /* 静态缓冲，足够放一行配置值 */
    val[0] = '\0';
    char line[512];
    size_t keylen = strlen(cfg_key);
    while (fgets(line, sizeof(line), fp)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (strncmp(p, cfg_key, keylen) == 0) {
            char *eq = strchr(p, '=');
            if (!eq) continue;
            char *vstart = eq + 1;
            while (*vstart == ' ' || *vstart == '\t') vstart++;
            char *vend = vstart + strlen(vstart);
            while (vend > vstart && (vend[-1] == '\n' || vend[-1] == '\r' || vend[-1] == ' ' || vend[-1] == '\t')) vend--;
            *vend = '\0';
            strncpy(val, vstart, sizeof(val) - 1);
            val[sizeof(val) - 1] = '\0';
            break;
        }
    }
    fclose(fp);
    return val[0] ? val : defval;
}
#endif
#if defined(__APPLE__)
#include <sys/kern_control.h>
#include <net/if.h>
#include <net/if_utun.h>
#elif defined(__FreeBSD__)
#include <net/if.h>
#include <net/if_tun.h>
#else
#include <linux/if.h>
#include <linux/if_tun.h>
#include <linux/if_ether.h>	/* struct ethhdr */
#endif

#endif // defined(_WINDOWS)
 
#define NET_BUFLEN (16*1024) // バッファ1つの長さ（XXX: パケットサイズの最大値にしないと無駄。もっと言えば可変長で大きな1つのバッファに入れるべき？）
#define NET_ARYLEN (128) // バッファの数

	NP2NET	np2net;
	
static OEMCHAR np2net_tapName[MAX_PATH]; // TAPデバイス名

static int		np2net_hThreadexit = 0; // スレッド終了フラグ

#if defined(_WINDOWS)
static char *GetNetWorkDeviceGuid(const char *, char *, DWORD); // TAPデバイス名からGUIDを取得する

static HANDLE	np2net_hTap = INVALID_HANDLE_VALUE; // TAPデバイスの読み書きハンドル
static HANDLE	np2net_hThreadR = NULL; // Read用スレッド
static HANDLE	_hThreadW = NULL; // Write用スレッド
static HANDLE	np2net_thread_eventhandle = INVALID_HANDLE_VALUE; // 送受信要求用
#else

// for Linux
static int	np2net_hTap = -1; // TAPデバイスの読み書きハンドル
static int			np2net_hThreadE = 0; // Thread Running Flag
static pthread_t	np2net_hThreadR = NULL; // Read用スレッド
static pthread_t	np2net_hThreadW = NULL; // Write用スレッド
static pthread_t	np2net_thread_eventhandle = 0; // 送受信要求用
#endif // defined(_WINDOWS)

static UINT8	np2net_membuf[NET_ARYLEN][NET_BUFLEN]; // 送信用バッファ
static int		np2net_membuflen[NET_ARYLEN]; // 送信用バッファにあるデータの長さ
static int		np2net_membuf_readpos = 0; // バッファ読み取り位置
static int		np2net_membuf_writepos = 0; // バッファ書き込み位置

static int		np2net_pmm = 0; // CPU負荷低減モード（通信は若干遅くなると思われる）
static int		np2net_highspeedmode = 0; // 高速送受信モード
static UINT32		np2net_highspeeddatacount = 0; // 送受信データ数カウンタ

#if defined(_WINDOWS)
static BOOL np2net_cs_initialized = 0; // np2net クリティカルセクション 初期化済みフラグ
static CRITICAL_SECTION	np2net_cs = {0}; // np2net クリティカルセクション
static void np2net_cs_Initialize(){
	if(!np2net_cs_initialized){
		InitializeCriticalSection(&np2net_cs);
		np2net_thread_eventhandle = CreateEvent(NULL, FALSE, FALSE, NULL);
		np2net_cs_initialized = TRUE;
	}
}
static void np2net_cs_Finalize(){
	if(np2net_cs_initialized){
		DeleteCriticalSection(&np2net_cs);
		CloseHandle(np2net_thread_eventhandle);
		np2net_cs_initialized = FALSE;
	}
}
void np2net_cs_EnterCriticalSection(){
	if(np2net_cs_initialized){
		EnterCriticalSection(&np2net_cs);
	}
}
void np2net_cs_LeaveCriticalSection(){
	if(np2net_cs_initialized){
		LeaveCriticalSection(&np2net_cs);
	}
}
#endif // defined(_WINDOWS)

#if defined(_WINDOWS)
// パケットデータを TAP へ書き出す
static int doWriteTap(HANDLE hTap, const UCHAR *pSendBuf, DWORD len, OVERLAPPED *ovl)
{
	DWORD dwWriteLen;

	np2net_cs_EnterCriticalSection();
	if (!WriteFile(hTap, pSendBuf, len, &dwWriteLen, ovl)) {
		DWORD err = GetLastError();
		np2net_cs_LeaveCriticalSection();
		if (err == ERROR_IO_PENDING) {
			DWORD beginTime = GETTICK();
			int cancel = 0;
			// 完了待ち
			while(1){
				if (WaitForSingleObject(ovl->hEvent, 1000) == WAIT_OBJECT_0){
					BOOL result;
					np2net_cs_EnterCriticalSection();
					result = GetOverlappedResult(np2net_hTap, ovl, &dwWriteLen, FALSE);
					err = GetLastError();
					np2net_cs_LeaveCriticalSection();
					if(cancel){
						dwWriteLen = len; // 書けたことにする
					}
					if(result) break;
					if (err != ERROR_IO_INCOMPLETE) {
						break;
					}
				}
				if(!cancel && GETTICK() - beginTime > 3000){
					//CancelIoEx(np2net_hTap, ovl); // 秒単位で終わらないのはおかしいのでキャンセル
					cancel = 1;
				}
				if(np2net_hThreadexit){
					break;
				}
				//if(((np2net_membuf_writepos - np2net_membuf_readpos) & (NET_ARYLEN - 1)) < NET_ARYLEN/4){
					Sleep(0);
				//}else{
				//	Sleep(1);
				//}
			}
			if(dwWriteLen==0){
				return 1;
			}
		} else {
			TRACEOUT(("LGY-98: WriteFile err=0x%08X¥n", err));
			return -1;
		}
	}else{
		np2net_cs_LeaveCriticalSection();
	}
	//TRACEOUT(("LGY-98: send %u bytes¥n", dwWriteLen));
	return 0;
}

#else

// for Linux
// パケットデータを TAP へ書き出す
static int doWriteTap(int hTap, const UINT8 *pSendBuf, UINT32 len)
{
#if defined(USE_SLIRP)
	if (!g_vdeslirp) return -1;
	ssize_t n = vdeslirp_send(g_vdeslirp, pSendBuf, len);
	return (n == (ssize_t)len) ? 0 : -1;
#else

	#define ETHERDATALEN_MIN 46
	UINT32 dwWriteLen;

	if ((dwWriteLen = write(hTap, pSendBuf, len)) == -1) {
		TRACEOUT(("LGY-98: WriteFile err"));
		return -1;
	}
	//TRACEOUT(("LGY-98: send %u bytes\n", dwWriteLen));
	return 0;
#endif
}

#endif // defined(_WINDOWS)

// パケットデータをバッファに送る（実際の送信はnp2net_ThreadFuncW内で行われる）
static int sendDataToBuffer(const UINT8 *pSendBuf, UINT32 len){
	if(len > NET_BUFLEN){
		TRACEOUT(("LGY-98: too large packet!! %d bytes", len));
		return 1;
	}
	if(np2net_membuf_readpos==(np2net_membuf_writepos+1)%NET_ARYLEN){
		np2net_highspeedmode = 1;
		TRACEOUT(("LGY-98: buffer full"));
		while(np2net_membuf_readpos==(np2net_membuf_writepos+1)%NET_ARYLEN){
			//Sleep(0); // バッファがいっぱいなので待つ
			return 1; // バッファがいっぱいなので捨てる
		}
	}
	if(NET_BUFLEN < len){
		return 1; // 巨大パケット（？）は捨てる
	}
	memcpy(np2net_membuf[np2net_membuf_writepos], pSendBuf, len);
	np2net_membuflen[np2net_membuf_writepos] = len;
	np2net_membuf_writepos = (np2net_membuf_writepos+1)%NET_ARYLEN;
#if defined(_WINDOWS)
	SetEvent(np2net_thread_eventhandle);
#endif
	return 0;
}

// パケット送信時に呼ばれる（デフォルト処理）
static void np2net_default_send_packet(const UINT8 *buf, int size)
{
	sendDataToBuffer(buf, size);
}
// パケット受信時に呼ばれる（デフォルト処理）
static void np2net_default_recieve_packet(const UINT8 *buf, int size)
{
	// 何もしない
}

#if defined(_WINDOWS)
//  非同期で通信してみる（Write）
static unsigned int __stdcall np2net_ThreadFuncW(LPVOID vdParam) {
	HANDLE hEvent = NULL;
	OVERLAPPED ovl;

	// OVERLAPPED非同期書き込み準備
	memset(&ovl, 0, sizeof(OVERLAPPED));
	ovl.hEvent = hEvent = CreateEvent(NULL, FALSE, FALSE, NULL);
	if (hEvent == NULL) return 0;
	ovl.Offset = 0;
	ovl.OffsetHigh = 0;

	while (WaitForSingleObject(np2net_thread_eventhandle, INFINITE) == WAIT_OBJECT_0)
	{
		if (np2net_hThreadexit) break;
		while (np2net_membuf_readpos != np2net_membuf_writepos)
		{
			if (np2net_hThreadexit) break;
			doWriteTap(np2net_hTap, (UCHAR*)(np2net_membuf[np2net_membuf_readpos]), np2net_membuflen[np2net_membuf_readpos], &ovl);
			np2net_membuf_readpos = (np2net_membuf_readpos + 1) % NET_ARYLEN;
		}
	}
	CloseHandle(hEvent);
	hEvent = NULL;
	return 0;
}
//  非同期で通信してみる（Read）
static unsigned int __stdcall np2net_ThreadFuncR(LPVOID vdParam) {
	HANDLE hEvent = NULL;
	DWORD dwLen;
	OVERLAPPED ovl;
	int nodatacount = 0;
	int sleepcount = 0;
	int timediff = 0;
	CHAR* np2net_Buf = (CHAR*)malloc(NET_BUFLEN);
	if (!np2net_Buf) {
		return 0;
	}

	// OVERLAPPED非同期読み取り準備
	memset(&ovl, 0, sizeof(OVERLAPPED));
	ovl.hEvent = hEvent = CreateEvent(NULL, FALSE, FALSE, NULL);
	if (hEvent == NULL) {
		free(np2net_Buf);
		return 0;
	}
	ovl.Offset = 0;
	ovl.OffsetHigh = 0;
 
	while (!np2net_hThreadexit) {
		np2net_cs_EnterCriticalSection();
		if (!ReadFile(np2net_hTap, np2net_Buf, NET_BUFLEN, &dwLen, &ovl)) {
			DWORD err = GetLastError();
			np2net_cs_LeaveCriticalSection();
			if (err == ERROR_IO_PENDING) {
				// 読み取り待ち
				while(1){
					if (WaitForSingleObject(ovl.hEvent, 1000) == WAIT_OBJECT_0){
						BOOL result;
						np2net_cs_EnterCriticalSection();
						result = GetOverlappedResult(np2net_hTap, &ovl, &dwLen, FALSE);
						err = GetLastError();
						np2net_cs_LeaveCriticalSection();
						if(result) break;
						if (err != ERROR_IO_INCOMPLETE) {
							break;
						}
					}
					if(np2net_hThreadexit){
						break;
					}
					Sleep(0);
				}
				if(dwLen>0){
					//TRACEOUT(("LGY-98: recieve %u bytes¥n", dwLen));
					np2net.recieve_packet((UINT8*)np2net_Buf, dwLen); // 受信できたので通知する
				}
			} else {
				// 読み取りエラー
				printf("TAP-Win32: ReadFile err=0x%08X\n", err);
				//CloseHandle(hTap);
				//return -1;
				Sleep(1);
			}
		} else {
			np2net_cs_LeaveCriticalSection();
			// 読み取り成功
			if(dwLen>0){
				//TRACEOUT(("LGY-98: recieve %u bytes\n", dwLen));
				np2net.recieve_packet((UINT8*)np2net_Buf, dwLen); // 受信できたので通知する
			}else{
				Sleep(1);
			}
		}
	}
	CloseHandle(hEvent);
	hEvent = NULL;
	free(np2net_Buf);
	return 0;
}
#else
// for Linux
//  非同期で通信してみる（Write）
static void* np2net_ThreadFuncW(void *thdata) {
	while (!np2net_hThreadexit) {
		if(np2net.recieve_packet != np2net_default_recieve_packet){
			if(np2net_membuf_readpos!=np2net_membuf_writepos){
				doWriteTap(np2net_hTap, np2net_membuf[np2net_membuf_readpos], np2net_membuflen[np2net_membuf_readpos]);
				np2net_membuf_readpos = (np2net_membuf_readpos+1)%NET_ARYLEN;
			}else{
				sched_yield();
			}
		}else{
			sleep(1000);
		}
	}
	return (void*) NULL;
}
//  非同期で通信してみる（Read）
static void* np2net_ThreadFuncR(void *thdata) {
#if defined(USE_SLIRP)
	UINT8 buf[NET_BUFLEN];
	int fd = vdeslirp_fd(g_vdeslirp);
	fd_set rfds;
	struct timeval tv;

	while (g_slirp_running && !np2net_hThreadexit) {
		FD_ZERO(&rfds);
		FD_SET(fd, &rfds);
		tv.tv_sec = 0;
		tv.tv_usec = 100000;
		int ret = select(fd + 1, &rfds, NULL, NULL, &tv);
		if (ret > 0 && FD_ISSET(fd, &rfds)) {
			ssize_t n = vdeslirp_recv(g_vdeslirp, buf, sizeof(buf));
			if (n > 0) {
				np2net.recieve_packet(buf, (int)n);
				np2net_highspeeddatacount += n;
			}
		}
	}
	return (void*) NULL;
#else
	UINT32 dwLen;
	UINT8 np2net_Buf[NET_BUFLEN];

	while (!np2net_hThreadexit) {
		if ((dwLen = read(np2net_hTap, np2net_Buf, NET_BUFLEN)) < 0) {
			// 読み取りエラー
			printf("TAP-Win32: ReadFile err");
			sched_yield();
		} else {
			// 読み取り成功
			if(dwLen>0){
				//TRACEOUT(("LGY-98: recieve %u bytes\n", dwLen));
				np2net.recieve_packet((UINT8*)np2net_Buf, dwLen); // 受信できたので通知する
				np2net_highspeeddatacount += dwLen;
			}else{
				sched_yield();
			}
		}
	}
	return (void*) NULL;
#endif
}

#endif // defined(_WINDOWS)

//  TAPデバイスを閉じる
static void np2net_closeTAP(){
#if defined(_WINDOWS)
	ULONG status = FALSE;
	DWORD dwLen;
    if (np2net_hTap != INVALID_HANDLE_VALUE) {
		if(np2net_hThreadR){
			np2net_hThreadexit = 1;
			SetEvent(np2net_thread_eventhandle);
			if(WaitForSingleObject(np2net_hThreadR, 10000) == WAIT_TIMEOUT){
				TerminateThread(np2net_hThreadR, 0);
			}
			if(WaitForSingleObject(np2net_hThreadW, 10000) == WAIT_TIMEOUT){
				TerminateThread(np2net_hThreadW, 0);
			}
			np2net_membuf_readpos = np2net_membuf_writepos;
			np2net_hThreadexit = 0;
			CloseHandle(np2net_hThreadR);
			CloseHandle(np2net_hThreadW);
			np2net_hThreadR = NULL;
			np2net_hThreadW = NULL;
		}
		
		// TAP デバイスを非アクティブに
		status = FALSE;
		if (!DeviceIoControl(np2net_hTap,TAP_IOCTL_SET_MEDIA_STATUS,
					&status, sizeof(status), &status, sizeof(status),
					&dwLen, NULL)) {
			TRACEOUT(("LGY-98: TAP_IOCTL_SET_MEDIA_STATUS err"));
		}
 
		CloseHandle(np2net_hTap);
		TRACEOUT(("LGY-98: TAP is closed"));
		np2net_hTap = INVALID_HANDLE_VALUE;
    }
#else
    if (np2net_hTap >= 0) {
		if(np2net_hThreadE){
			np2net_hThreadexit = 1;
			pthread_join(np2net_hThreadR , NULL);
			pthread_join(np2net_hThreadW , NULL);
			np2net_membuf_readpos = np2net_membuf_writepos;
			np2net_hThreadexit = 0;
			np2net_hThreadR = NULL;
			np2net_hThreadW = NULL;
			np2net_hThreadE = 0;
		}
        close(np2net_hTap);
		np2net_hTap = -1;
		TRACEOUT(("LGY-98: TAP is closed"));
    }
#if defined(USE_SLIRP) && !defined(_WINDOWS)
    if (g_vdeslirp) {
        g_slirp_running = 0;
        pthread_join(g_slirp_thread, NULL);
        vdeslirp_close(g_vdeslirp);
        g_vdeslirp = NULL;
    }
#endif // defined(_WINDOWS)
}
#endif
//  TAPデバイスを開く
static int np2net_openTAP(const char* tapname){
#if defined(USE_SLIRP) && !defined(_WINDOWS)
    SlirpConfig cfg;
    vdeslirp_init(&cfg, VDE_INIT_DEFAULT);
    g_vdeslirp = vdeslirp_open(&cfg);
    if (!g_vdeslirp) {
        TRACEOUT(("LGY-98: vdeslirp_open failed"));
        return 2;
    }

    g_slirp_running = 1;
    np2net_hThreadE = 1;
    if (pthread_create(&g_slirp_thread, NULL, np2net_ThreadFuncR, NULL) != 0) {
        TRACEOUT(("LGY-98: thread_create(READ) err"));
        g_slirp_running = 0;
        np2net_hThreadE = 0;
        vdeslirp_close(g_vdeslirp);
        g_vdeslirp = NULL;
        return 3;
    }
    if (pthread_create(&np2net_hThreadW, NULL, np2net_ThreadFuncW, NULL) != 0) {
        TRACEOUT(("LGY-98: thread_create(WRITE) err"));
        g_slirp_running = 0;
        pthread_join(g_slirp_thread, NULL);
        np2net_hThreadE = 0;
        vdeslirp_close(g_vdeslirp);
        g_vdeslirp = NULL;
        return 3;
    }
    sleep(200000); // 200ms
    TRACEOUT(("LGY-98: vdeslirp is opened"));
    
     /* ---------- 端口转发：让 Termux (宿主) 能连入 PC-98 (guest) ---------- */
 {
     struct in_addr host_addr, guest_addr;
 //环境变量优先，次而np2kai.cfg
     //const char *guest_env = getenv("NP2KAI_GUEST_IP");
     //const char *guest_ip  = (guest_env && *guest_env) ? guest_env : "10.0.2.15";
     const char *guest_ip = slirp_get_config("NP2KAI_GUEST_IP", "NP2KAI_GUEST_IP", "10.0.2.15");
     if (inet_aton(guest_ip, &guest_addr) == 0) {
      fprintf(stderr, "[net] bad NP2KAI_GUEST_IP='%s', use 10.0.2.15\n", guest_ip);
      inet_aton("10.0.2.15", &guest_addr);
       guest_ip = "10.0.2.15";
    }

       const char *host_str_cfg = slirp_get_config("NP2KAI_FWD_HOST", "NP2KAI_FWD_HOST", "loopback");
if (strcmp(host_str_cfg, "any") == 0) {
    host_addr.s_addr = htonl(INADDR_ANY);
} else {
    host_addr.s_addr = htonl(INADDR_LOOPBACK);
}

        const char *host_str = (host_addr.s_addr == htonl(INADDR_ANY)) ? "0.0.0.0" : "127.0.0.1";

        const char *fwd_env = slirp_get_config("NP2KAI_FWD", "NP2KAI_FWD", NULL);
        if (fwd_env && *fwd_env) {
            char buf[512];
            strncpy(buf, fwd_env, sizeof(buf) - 1);
            buf[sizeof(buf) - 1] = '\0';
            char *save = NULL;
            for (char *tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
                int is_udp = 0;
                if (*tok == 'u' || *tok == 'U') { is_udp = 1; tok++; }
                int hp = 0, gp = 0;
                if (sscanf(tok, "%d:%d", &hp, &gp) == 2 && hp > 0 && gp > 0 && hp < 65536 && gp < 65536) {
                    if (vdeslirp_add_fwd(g_vdeslirp, is_udp, host_addr, hp, guest_addr, gp) < 0) {
                        fprintf(stderr, "[net] add_fwd %s %d->%d failed: %s\n",
                                is_udp ? "UDP" : "TCP", hp, gp, strerror(errno));
                                vdeslirp_remove_fwd(g_vdeslirp, is_udp, host_addr, hp);
                    } else {
                        fprintf(stderr, "[net] fwd %s %s:%d -> %s:%d\n",
                                is_udp ? "UDP" : "TCP", host_str, hp, guest_ip, gp);
                    }
                } else {
                    fprintf(stderr, "[net] bad NP2KAI_FWD entry '%s' (skip)\n", tok);
                }
            }
        } else {
            static const struct { int hp; int gp; int udp; const char *name; } defaults[] = {
                { 2323, 23, 0, "telnet" },
                { 2222, 22, 0, "ssh"    },
                { 8080, 80, 0, "http"   },
            };
            
            for (size_t i = 0; i < sizeof(defaults)/sizeof(defaults[0]); i++) {
                if (vdeslirp_add_fwd(g_vdeslirp, defaults[i].udp, host_addr, defaults[i].hp, guest_addr, defaults[i].gp) < 0) {
                    fprintf(stderr, "[net] add_fwd %s %d->%d failed: %s\n",
                            defaults[i].name, defaults[i].hp, defaults[i].gp, strerror(errno));
                            vdeslirp_remove_fwd(g_vdeslirp, defaults[i].udp, host_addr, defaults[i].hp);
                } else {
                    fprintf(stderr, "[net] fwd %s %s:%d -> %s:%d\n",
                            defaults[i].name, host_str, defaults[i].hp, guest_ip, defaults[i].gp);
                }
            }
        }
  }
    /* ---------- fwd end ---------- */
    
    return 0;
#else
#if defined(_WINDOWS)
	unsigned int dwID;
	DWORD dwLen;
	ULONG status = TRUE;
	char Buf[2048];
	char DevicePath[256];
	char TAPname[MAX_PATH] = "TAP1";
	wchar_t wDevicePath[256];

	if(*tapname){
		strcpy(TAPname, tapname);
	}

	np2net_closeTAP();

	if (!GetNetWorkDeviceGuid(TAPname, Buf, 2048)) {
		TRACEOUT(("LGY-98: [%s] GUID is not found\n", TAPname));
		return 1;
	}
	TRACEOUT(("LGY-98: [%s] GUID = %s\n", TAPname, Buf));
	sprintf(DevicePath, DEVICE_PATH_FMT, Buf);

	codecnv_utf8toucs2(wDevicePath, MAX_PATH, DevicePath, -1);
	np2net_hTap = CreateFileW(wDevicePath, GENERIC_READ | GENERIC_WRITE,
		0, 0, OPEN_EXISTING,
		FILE_ATTRIBUTE_SYSTEM | FILE_FLAG_OVERLAPPED, 0);

	if (np2net_hTap == INVALID_HANDLE_VALUE) {
		DWORD err = GetLastError();
		TRACEOUT(("LGY-98: Failed to open [%s] error:%d", DevicePath, err));
		return 2;
	}

	TRACEOUT(("LGY-98: TAP is opened"));

	status = TRUE;
	if (!DeviceIoControl(np2net_hTap,TAP_IOCTL_SET_MEDIA_STATUS,
				&status, sizeof(status), &status, sizeof(status),
				&dwLen, NULL)) {
		TRACEOUT(("LGY-98: TAP_IOCTL_SET_MEDIA_STATUS err"));
		np2net_closeTAP();
		return 3;
	}

	np2net_hThreadR = (HANDLE)_beginthreadex(NULL , 0 , np2net_ThreadFuncR  , NULL , 0 , &dwID);
	np2net_hThreadW = (HANDLE)_beginthreadex(NULL , 0 , np2net_ThreadFuncW , NULL , 0 , &dwID);
#else
	struct ifreq ifr;
#if defined(__APPLE__) || defined(__FreeBSD__)
	np2net_hTap = open("/dev/tap0", O_RDWR);
#else
	np2net_hTap = open("/dev/net/tun", O_RDWR);
#endif
	if(np2net_hTap < 0){
#if defined(__APPLE__) || defined(__FreeBSD__)
		TRACEOUT(("LGY-98: Failed to open [%s]", "/dev/tap0"));
#else
		TRACEOUT(("LGY-98: Failed to open [%s]", "/dev/net/tun"));
#endif
		return 2;
	}
	memset(&ifr, 0, sizeof(ifr));

#if ! (defined(__APPLE__) || defined(__FreeBSD__))
	ifr.ifr_flags = IFF_TAP | IFF_NO_PI;
	strcpy(ifr.ifr_name, "tap%d");

	if (ioctl(np2net_hTap, TUNSETIFF, (void *)&ifr) < 0) {
		TRACEOUT(("LGY-98: TUNSETIFF err"));
		np2net_closeTAP();
		return 3;
	}
#endif
	np2net_hThreadE = 1;
	if(pthread_create(&np2net_hThreadR , NULL , np2net_ThreadFuncR, NULL) != 0){
		TRACEOUT(("LGY-98: thread_create(READ) err"));
		np2net_hThreadE = 0;
		np2net_closeTAP();
		return 3;
	}
	if(pthread_create(&np2net_hThreadW , NULL , np2net_ThreadFuncW , NULL) != 0){
		TRACEOUT(("LGY-98: thread_create(WRITE) err"));
		np2net_closeTAP();
		return 3;
	}

	TRACEOUT(("LGY-98: TAP is opened"));
#endif // defined(_WINDOWS)
	return 0;
#endif
}

// NP2起動時の処理
void np2net_init(void)
{
#if defined(_WINDOWS)
	np2net_cs_Initialize();
#endif // defined(NP2_WIN)

	memset(np2net_tapName, 0, sizeof(np2net_tapName));
	np2net.send_packet = np2net_default_send_packet;
	np2net.recieve_packet = np2net_default_recieve_packet;
}
// リセット時に呼ばれる？
void np2net_reset(const NP2CFG *pConfig){
	strcpy(np2net_tapName, pConfig->np2nettap);
	if(pConfig->uselgy98){ // XXX: 使われていないならTAPデバイスはオープンしない
		np2net_openTAP(np2net_tapName);
	}
}
// リセット時に呼ばれる？（np2net_resetより後・iocore_attach〜が使える）
void np2net_bind(void){
}
// NP2終了時の処理
void np2net_shutdown(void)
{
	np2net_hThreadexit = 1;
#if defined(_WINDOWS)
	SetEvent(np2net_thread_eventhandle);
#endif
	np2net_closeTAP();

#ifdef SUPPORT_LGY98
	lgy98_shutdown();
#endif
#if defined(_WINDOWS)
	np2net_cs_Finalize();
#endif

}

#if defined(_WINDOWS)
// 参考文献: http://dsas.blog.klab.org/archives/51012690.html

// ネットワークデバイス表示名からデバイス GUID 文字列を検索
static char *GetNetWorkDeviceGuid(const char *pDisplayName, char *pszBuf, DWORD cbBuf)
{
  const wchar_t *SUBKEY = L"SYSTEM\\CurrentControlSet\\Control\\Network";
 
#define BUFSZ 256
  // HKLM\SYSTEM\\CurrentControlSet\\Control\\Network\{id1]\{id2}\Connection\Name が
  // ネットワークデバイス名（ユニーク）の格納されたエントリであり、
  // {id2} がこのデバイスの GUID である
 
  HKEY hKey1, hKey2, hKey3;
  LONG nResult;
  DWORD dwIdx1, dwIdx2;
  char szData[64];
  wchar_t *pKeyName1, *pKeyName2, *pKeyName3, *pKeyName4;

  DWORD dwSize, dwType = REG_SZ;
  BOOL bDone = FALSE;
  FILETIME ft;

  hKey1 = hKey2 = hKey3 = NULL;
  pKeyName1 = pKeyName2 = pKeyName3 = pKeyName4 = NULL;
 
  // 主キーのオープン
  nResult = RegOpenKeyExW(HKEY_LOCAL_MACHINE, SUBKEY, 0, KEY_READ, &hKey1);
  if (nResult != ERROR_SUCCESS) {
    return NULL;
  }
  pKeyName1 = (wchar_t*)malloc(sizeof(wchar_t)*BUFSZ);
  pKeyName2 = (wchar_t*)malloc(sizeof(wchar_t)*BUFSZ);
  pKeyName3 = (wchar_t*)malloc(sizeof(wchar_t)*BUFSZ);
  pKeyName4 = (wchar_t*)malloc(sizeof(wchar_t)*BUFSZ);
 
  dwIdx1 = 0;
  while (bDone != TRUE) { // {id1} を列挙するループ
 
    dwSize = BUFSZ;
    nResult = RegEnumKeyExW(hKey1, dwIdx1++, pKeyName1,
                          &dwSize, NULL, NULL, NULL, &ft);
    if (nResult == ERROR_NO_MORE_ITEMS) {
      break;
    }
 
    // SUBKEY\{id1} キーをオープン
    swprintf(pKeyName2, BUFSZ, L"%ls\\%ls", SUBKEY, pKeyName1);
    nResult = RegOpenKeyExW(HKEY_LOCAL_MACHINE, pKeyName2,
                          0, KEY_READ, &hKey2);
    if (nResult != ERROR_SUCCESS) {
      continue;
    }
    dwIdx2 = 0;
    while (1) { // {id2} を列挙するループ
      dwSize = BUFSZ;
      nResult = RegEnumKeyExW(hKey2, dwIdx2++, pKeyName3,
                          &dwSize, NULL, NULL, NULL, &ft);
      if (nResult == ERROR_NO_MORE_ITEMS) {
        break;
      }
 
      if (nResult != ERROR_SUCCESS) {
        continue;
      }
 
      // SUBKEY\{id1}\{id2]\Connection キーをオープン
      swprintf(pKeyName4, BUFSZ, L"%ls\\%ls\\%ls",
                      pKeyName2, pKeyName3, L"Connection");
      nResult = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      pKeyName4, 0, KEY_READ, &hKey3);
      if (nResult != ERROR_SUCCESS) {
        continue;
      }
 
      // SUBKEY\{id1}\{id2]\Connection\Name 値を取得
      dwSize = sizeof(szData);
      nResult = RegQueryValueExW(hKey3, L"Name",
                      0, &dwType, (LPBYTE)szData, &dwSize);
 
      if (nResult == ERROR_SUCCESS) {
        if (stricmp(szData, pDisplayName) == 0) {
          codecnv_ucs2toutf8(pszBuf, MAX_PATH, pKeyName3, -1);
          bDone = TRUE;
          break;
        }
      }
      RegCloseKey(hKey3);
      hKey3 = NULL;
    }
    RegCloseKey(hKey2);
    hKey2 = NULL;
  }
 
  if (hKey1) { RegCloseKey(hKey1); }
  if (hKey2) { RegCloseKey(hKey2); }
  if (hKey3) { RegCloseKey(hKey3); }
 
  if (pKeyName1) { free(pKeyName1); }
  if (pKeyName2) { free(pKeyName2); }
  if (pKeyName3) { free(pKeyName3); }
  if (pKeyName4) { free(pKeyName4); }
 
  // GUID を発見できず
  if (bDone != TRUE) {
    return NULL;
  }
  return pszBuf;
}
#endif // defined(NP2_WIN)

#endif	/* SUPPORT_NET */
