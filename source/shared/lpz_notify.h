/* (0043) no 10.20 o toast JSON devolve 0 e nao aparece: abaixo do 11.00 (ou se falhar) manda tambem o pedido do kernel */
#pragma once
int sceNotificationSend(int userId, bool isLogged, const char *payload);
typedef struct { char useless1[45]; char message[3075]; } lpz_notify_req_t;
int sceKernelSendNotificationRequest(int, lpz_notify_req_t *, size_t, int);
#ifndef LPZ_NOTIFY_KERNEL_BELOW
#define LPZ_NOTIFY_KERNEL_BELOW 0x11000000u
#endif
static void lpz_notify(const char *msg) {
  char safe[384]; size_t n = 0;
  for (const char *p = msg; *p && n < sizeof safe - 1; p++) safe[n++] = (*p == '"' || *p == '\\') ? '\'' : *p;
  safe[n] = 0;
  char buf[896];
  snprintf(buf, sizeof buf, "{\"rawData\":{\"viewTemplateType\":\"InteractiveToastTemplateB\",\"channelType\":\"Downloads\",\"useCaseId\":\"IDC\",\"toastOverwriteType\":\"No\",\"isImmediate\":true,\"priority\":100,\"viewData\":{\"message\":{\"body\":\"%s\"}},\"platformViews\":{}},\"createdDateTime\":\"2026-01-01T00:00:00.000Z\",\"expirationDuration\":0,\"queueType\":\"NotificationQueue\",\"viewTemplateType\":\"InteractiveToastTemplateB\",\"localNotificationId\":\"lpzfg\"}", safe);
  int rc_json = sceNotificationSend(0xFE, true, buf);
  uint32_t fw = kernel_get_fw_version();
  int rc_kern = 0, kern_sent = rc_json != 0 || fw < LPZ_NOTIFY_KERNEL_BELOW;
  if (kern_sent) {
    static lpz_notify_req_t req; memset(&req, 0, sizeof req);
    strncpy(req.message, msg, sizeof req.message - 1);
    rc_kern = sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
  }
  FILE *l = fopen("/data/lpz/LPZ_LOG.txt", "a");
  if (l) { char k[16]; if (!kern_sent) snprintf(k, sizeof k, "-"); else snprintf(k, sizeof k, "%#x", (unsigned)rc_kern);
           fprintf(l, "notificacao: \"%s\" json rc=%#x kernel rc=%s (fw %x.%02x)\n", msg, (unsigned)rc_json, k,
                   (fw >> 24) & 0xff, (fw >> 16) & 0xff); fclose(l); }
}
