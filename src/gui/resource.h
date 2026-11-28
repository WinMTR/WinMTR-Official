#pragma once

#define IDI_WINMTR              101

// Menus & Commands
#define IDM_EXPORT_TEXT         2001
#define IDM_EXPORT_JSON         2002
#define IDM_EXPORT_CSV          2003
#define IDM_EXPORT_MARKDOWN     2004
#define IDM_EXPORT_HTML         2005
#define IDM_COPY_TEXT           2011
#define IDM_COPY_JSON           2012
#define IDM_COPY_MARKDOWN       2013
#define IDM_COPY_CSV            2014

#define IDM_CTX_COPY_IP         2101
#define IDM_CTX_COPY_HOST       2102
#define IDM_CTX_COPY_ROW        2103
#define IDM_CTX_TRACE_HOP       2104
#define IDM_CTX_RDAP_LOOKUP     2105
#define IDM_CTX_PROPERTIES      2106

#define IDM_THEME_SYSTEM        2201
#define IDM_THEME_LIGHT         2202
#define IDM_THEME_DARK          2203

// Main window controls
#define IDC_COMBO_HOST          3001
#define IDC_COMBO_FAMILY        3002
#define IDC_COMBO_PROTO         3003
#define IDC_BTN_START           3004
#define IDC_BTN_PAUSE           3005
#define IDC_BTN_RESET           3006
#define IDC_BTN_NEWTAB          3007
#define IDC_BTN_CLOSETAB        3008
#define IDC_BTN_EXPORT          3009
#define IDC_BTN_OPTIONS         3010
#define IDC_TAB_SESSIONS        3011
#define IDC_LIST_HOPS           3012
#define IDC_STATUS_BAR          3013

// Options dialog
#define IDD_OPTIONS             4000
#define IDC_OPT_INTERVAL        4001
#define IDC_OPT_SIZE            4002
#define IDC_OPT_MAXHOPS         4003
#define IDC_OPT_TIMEOUT         4004
#define IDC_OPT_PORT            4005
#define IDC_OPT_DNS             4006
#define IDC_OPT_ASN             4007
#define IDC_OPT_THEME           4008
#define IDC_OPT_METRICS_PORT    4009
#define IDC_OPT_CLEAR_HISTORY   4010
