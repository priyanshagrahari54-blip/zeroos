#include <stdint.h>
#include <stddef.h>
#include "kstring.h"

static int failures;

void serial_write_public(const char *text) {
    (void)text;
}

static void expect(int condition) {
    if (!condition)
        ++failures;
}

int main(void) {
    char buffer[32];
    const char huge_width_format[] = "%999999999999999999999999999999999999d";
    int64_t min_value = INT64_MIN;
    uint64_t written;

    written = ksnprintf(buffer, sizeof(buffer), "%ld", min_value);
    expect(written == 20ULL);
    expect(buffer[0] == '-');
    expect(buffer[1] == '9');
    expect(buffer[19] == '8');
    expect(buffer[20] == '\0');

    written = ksnprintf(buffer, 8, huge_width_format, 7);
    expect(written == 7ULL);
    for (uint32_t i = 0; i < 7; ++i)
        expect(buffer[i] == ' ');
    expect(buffer[7] == '\0');

    /* The same untrusted width must remain bounded with a one-byte buffer. */
    buffer[0] = 'X';
    written = ksnprintf(buffer, 1, huge_width_format, 7);
    expect(written == 0ULL);
    expect(buffer[0] == '\0');

    if (failures) {
        return 1;
    }
    return 0;
}
