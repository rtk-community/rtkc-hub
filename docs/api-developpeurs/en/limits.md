# Limits and personal data

- The hub does not store the position sent to `advice`. Do not log that position,
  a GGA sentence, or a token in your own application.
- One GGA at connect, then at most one every 10 seconds.
- About 60 HTTP requests per minute per address. A `429` says how long to wait.
- RINEX jobs are at most 24 hours and are quota-limited. Reuse the same idempotency key
  to repeat a request.
- These packages are not published. Copy them or install them from a local checkout.
- Rover FFI bindings are not part of this tree yet.
