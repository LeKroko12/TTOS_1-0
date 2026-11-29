# Post-pipeline fix (M6, 2026-11-29, applied by hand after the wave)

- **`userspace/share/python/net_selftest.py`:** used `time.ticks_add`, which the
  TTOS `time` module does not provide (rev 5 §7.7: `ticks_ms`, `ticks_diff` only)
  -> selftest 31 `py_socket` FAIL (`AttributeError ... ticks_add`). Rewritten with
  `ticks_diff(ticks_ms(), start) >= 15000`.
