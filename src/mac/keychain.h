#pragma once
// C interface to the login keychain (keychain.m): one generic password per account under the "Lyren" service.
#ifdef __cplusplus
extern "C" {
#endif

// Off by default, with values kept in memory: a test or scripted run must neither overwrite the user's sign-ins nor
// make the system ask for their password. Only a normal start of the app turns the keychain on.
void lymac_keychain_enable(void);

// Returns 1 with a malloc'd copy in *data (free() it), 0 when there is no item, -1 on error with a message in err.
int lymac_keychain_get(const char *account, char **data, unsigned long *size, char *err, unsigned long err_size);
// Returns 0, or -1 with a message in err.
int lymac_keychain_set(const char *account, const char *data, unsigned long size, char *err, unsigned long err_size);
// Deletes every item. Returns 0, or -1 when one is left.
int lymac_keychain_clear(void);

#ifdef __cplusplus
}
#endif
