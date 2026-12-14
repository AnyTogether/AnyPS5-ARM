# libc

## change [tzname]

- [tzname](../../../core/libs/prx/libc/src/Time.cpp) (libc) points at the host's zone names, read at load and again by `tzset`: Windows CRT names are converted from the active ANSI code page to UTF-8 for guest `tzname`, while the abbreviations a `TZ` string gives (`EST5EDT` is `EST` and `EDT` on both hosts) stay unchanged. Without `TZ`, the CRT's full names such as `GMT Standard Time` are now valid UTF-8, though ICU's [uprv_tzname](https://github.com/unicode-org/icu/blob/457157a92aa053e632cc7fcfd0e12f8a943b2d11/icu4c/source/common/putil.cpp#L1244-L1264) (ES-DE in PPSA99169) still cannot map them to a zone ID. A payload process on a PS5 (firmware 13.60) read both names empty with `TZ` unset, and its `%Z` printed nothing whatever `tm_zone` held; the names a title process sees are not known; a PS4 Pro (firmware 10.71) prints nothing for `%Z` either and exports no `tzname`, so `strftime` prints nothing for `%Z` here

## change [strftime and asctime]

- [strftime and asctime](../../../core/libs/prx/libc/src/Time.cpp) (libc) follow a payload process on a PS5 (firmware 13.60) in the C locale. Out-of-range fields in `%G`, `%g`, `%V`, `%U` and `%W` follow the SDK 7.00 `libc.prx` that PPSA06416 ships, read from its disassembly and run, and are measured on a console only for the cases in the test; it counts a year divisible by 100 as leap only when `tm_year / 400` is 100 or -300. `%k`, `%l`, `%P`, `%s`, `%+`, `%v`, flags and widths are copied as written, `E` or `O` before an unknown conversion is dropped, and a format ending in either throws, where the console crashed. Negative fields print 0 and fields wrap at 100 (`%j` at 1000, `%u` and `%w` at 10); `%Y` and `%G` are the year mod 10000, `%C` is `tm_year / 100 + 19`. A negative weekday or month gives `Sun` or `Jan`. `%z` uses the guest zone's offset and `%Z` prints nothing, as on a PS4 Pro (firmware 10.71). `asctime_r` shares the `asctime` formatting, unmeasured; a null buffer throws

## add Functional

- [strptime](../../../core/libs/prx/libc/src/Strptime.cpp) (libc) - `%z` and `%Z` check and consume a zone (`Z`, `+hh[:]mm`, or letters) but store nothing, since the console's 36-byte `struct tm` has no `tm_gmtoff`; what the console's `strptime` accepts there is not measured.
