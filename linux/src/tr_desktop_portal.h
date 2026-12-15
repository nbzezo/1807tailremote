#pragma once

/* Called only by `up`, never by status/panel: starting asks the local user for
 * permission. The session is process-owned and shared by all viewer sessions. */
int tr_portal_init(void);
void tr_portal_shutdown(void);
int tr_portal_is_active(void);
int tr_portal_clipboard_available(void);
