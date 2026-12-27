#import <Foundation/Foundation.h>
#import <Security/Security.h>
#include <stdlib.h>
#include <string.h>

#include "keychain.h"

static bool enabled = false;
static NSMutableDictionary<NSString *, NSData *> *memory; // stands in for the keychain until it is enabled

void lymac_keychain_enable(void) {
    enabled = true;
}

static NSDictionary *query(const char *account) {
    return @{
        (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
        (__bridge id)kSecAttrService : @"Lyren",
        (__bridge id)kSecAttrAccount : @(account),
    };
}

static int fail(OSStatus status, char *err, unsigned long err_size) {
    NSString *msg = CFBridgingRelease(SecCopyErrorMessageString(status, NULL));
    snprintf(err, err_size, "Keychain: %s", msg ? msg.UTF8String : "unknown error");
    return -1;
}

static int copy_out(NSData *bytes, char **data, unsigned long *size) {
    if (!bytes) {
        return 0;
    }
    *size = bytes.length;
    *data = malloc(bytes.length ? bytes.length : 1);
    memcpy(*data, bytes.bytes, bytes.length);
    return 1;
}

int lymac_keychain_get(const char *account, char **data, unsigned long *size, char *err, unsigned long err_size) {
    @autoreleasepool {
        if (!enabled) {
            return copy_out(memory[@(account)], data, size);
        }
        NSMutableDictionary *q = [query(account) mutableCopy];
        q[(__bridge id)kSecReturnData] = @YES;
        q[(__bridge id)kSecMatchLimit] = (__bridge id)kSecMatchLimitOne;
        CFTypeRef out = NULL;
        OSStatus status = SecItemCopyMatching((__bridge CFDictionaryRef)q, &out);
        if (status == errSecItemNotFound) {
            return 0;
        }
        if (status != errSecSuccess) {
            return fail(status, err, err_size);
        }
        return copy_out(CFBridgingRelease(out), data, size);
    }
}

int lymac_keychain_set(const char *account, const char *data, unsigned long size, char *err, unsigned long err_size) {
    @autoreleasepool {
        NSData *bytes = [NSData dataWithBytes:data length:size];
        if (!enabled) {
            memory = memory ?: [NSMutableDictionary new];
            memory[@(account)] = bytes;
            return 0;
        }
        OSStatus status = SecItemUpdate((__bridge CFDictionaryRef)query(account), (__bridge CFDictionaryRef) @{(__bridge id)kSecValueData : bytes});
        if (status == errSecItemNotFound) {
            NSMutableDictionary *add = [query(account) mutableCopy];
            add[(__bridge id)kSecValueData] = bytes;
            add[(__bridge id)kSecAttrLabel] = @"Lyren sign-ins";
            status = SecItemAdd((__bridge CFDictionaryRef)add, NULL);
        }
        return status == errSecSuccess ? 0 : fail(status, err, err_size);
    }
}

int lymac_keychain_clear(void) {
    @autoreleasepool {
        [memory removeAllObjects];
        if (!enabled) {
            return 0;
        }
        OSStatus status = SecItemDelete((__bridge CFDictionaryRef) @{
            (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrService : @"Lyren",
            (__bridge id)kSecMatchLimit : (__bridge id)kSecMatchLimitAll,
        });
        return status == errSecSuccess || status == errSecItemNotFound ? 0 : -1;
    }
}
