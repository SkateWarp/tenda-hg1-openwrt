# Optical recovery and concurrency review

GLM 5.3 performed two source-only reviews with reasoning effort MAX and a 131072-token output limit. Both model responses finished normally. The second CLI process was terminated only after its completed response had been recorded. The prompts contain community GPL driver code and local Linux dependencies, without SDK files, unit identity, calibration or authentication data. The reviewer had no tool or device access.

The first review raised two conditional concerns whose actual dependencies were missing. Inspection of the pinned Linux 6.18.63 timer implementation shows that synchronous deletion retries detachment after the callback returns. Every independent FSM resume serializes with stop under bosa_lock. The recovery cancellation helper performs cached state writes and has no sleeping or cancellation primitive. The follow-up review withdrew both concerns; neither warrants a production change or an extra paused flag.

Preserving the first failure across the single qualified cold retry is intentional and does not alter recovery eligibility. The review identified a useful diagnostic improvement: the recovery retry can lose a distinct second non-timeout errno. A separate cached retry-error field and an initial/result log would retain both failures without changing return codes, inhibits, rate limits or calibration. That proposal remains pending implementation and meaningful regression checks.

These reviews establish source reasoning and dependency closure. They do not qualify optical registration, electrical fault recovery, OLT interoperability, AES, routed PPPoE or hardware acceleration. The no-fibre physical results belong to the NOR rollout report and its exact image.
