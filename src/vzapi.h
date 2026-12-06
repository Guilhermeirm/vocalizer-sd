/* ------------------------------------------------------------------ */
/* API do Vocalizer (copiada de veTypes.py)                            */
/* ------------------------------------------------------------------ */
typedef struct { void *pHandleData; uint32_t u32Check; } VE_HSAFE;
typedef struct { uint16_t fmtVersion; char *pBinBrokerInfo; void *pIHeap, *hHeap, *pICritSec, *hCSClass, *pIDataStream, *pIDataMapping, *hDataClass, *pILog, *hLog; } VE_INSTALL;
typedef struct { void *start; uint32_t cByte, cFlags; } VPLATFORM_MEMBLOCK;
typedef struct { uint16_t fmtVersion, u16NbrOfDataInstall; uint16_t **apDataInstall; VPLATFORM_MEMBLOCK stHeap; void *pDatPtr_Table; uint16_t *szBinaryBrokerFile, *szFileListFile; uint32_t rfu1, rfu2; } VPLATFORM_RESOURCES;
typedef struct { int eTextFormat; size_t cntTextLength; void *szInText; } VE_INTEXT;
typedef union { uint16_t usValue; char szStringValue[128]; } VE_PARAM_VALUE;
typedef struct { uint32_t ID; VE_PARAM_VALUE uValue; } VE_PARAM;
typedef struct { uint32_t eMessage; int32_t lValue; void *pParam; } VE_CALLBACKMSG;
typedef uint32_t (MS *VE_CBOUTNOTIFY)(VE_HSAFE, void *, VE_CALLBACKMSG *);
typedef struct { void *userData; VE_CBOUTNOTIFY pfOutNotify; } VE_OUTDEVINFO;
typedef struct { char szLanguage[128]; char szLanguageTLW[4]; char szVersion[128]; } VE_LANGUAGE;
typedef struct { char szVersion[128], szLanguage[128], szVoiceName[128], szVoiceAge[128], szVoiceType[128]; } VE_VOICEINFO;
typedef struct { uint32_t ulMrkInfo, eMrkType; size_t cntSrcPos, cntSrcTextLen, cntDestPos, cntDestLen; uint16_t usPhoneme; uint32_t ulMrkId, ulParam; char *szPromptID; } VE_MARKINFO;
typedef struct { uint32_t eAudioFormat; size_t cntPcmBufLen; void *pOutPcmBuf; size_t cntMrkListLen; VE_MARKINFO *pMrkList; } VE_OUTDATA;

enum { P_LANGUAGE = 1, P_VOICE = 2, P_FREQ = 4, P_CHARTYPE = 7, P_VOLUME = 8, P_RATE = 9, P_PITCH = 10, P_WAIT = 11, P_READMODE = 12, P_TEXTMODE = 13, P_MARKER = 19, P_INITMODE = 20 };
enum { MSG_OUTBUFREQ = 8, MSG_OUTBUFDONE = 0x10 };

static uint32_t (MS *ve_ttsInitialize)(VE_INSTALL *, VE_HSAFE *);
static uint32_t (MS *ve_ttsOpen)(VE_HSAFE, void *, void *, VE_HSAFE *);
static uint32_t (MS *ve_ttsSetParamList)(VE_HSAFE, VE_PARAM *, uint16_t);
static uint32_t (MS *ve_ttsSetOutDevice)(VE_HSAFE, VE_OUTDEVINFO *);
static uint32_t (MS *ve_ttsProcessText2Speech)(VE_HSAFE, VE_INTEXT *);
static uint32_t (MS *ve_ttsGetLanguageList)(VE_HSAFE, VE_LANGUAGE *, uint16_t *);
static uint32_t (MS *ve_ttsGetVoiceList)(VE_HSAFE, const char *, VE_VOICEINFO *, uint16_t *);
static uint32_t (MS *ve_ttsGetProductVersion)(uint8_t *);
static uint32_t (MS *ve_ttsClose)(VE_HSAFE);

static uint32_t (MS *ve_ttsGetParamList)(VE_HSAFE, VE_PARAM *, uint16_t);

