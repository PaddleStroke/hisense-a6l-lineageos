/* host-test stub (r5 F7) */
#pragma once
#define PROPERTY_VALUE_MAX 92
int property_get(const char *key, char *value, const char *default_value);
int property_set(const char *key, const char *value);
