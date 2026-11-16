# External model use

The user requires GLM work on this project to use OpenCode Go exclusively. Select `opencode-go/glm-5.3`, maximum reasoning effort and a maximum output budget of 131072 tokens. Do not use `opencode/glm-5.3`, a balance-backed provider or another provider as a fallback when Go refuses a request or exhausts its allowance. The same restriction applies to auxiliary model requests.

The user confirmed on 16 November 2026 that Go Extra Usage is disabled. Preserve that restriction and verify it again if the account or workspace changes. Keep provider and effective-parameter evidence without recording credentials. Existing historical OpenCode runners may select the former provider; inspect them before execution and use the Go-only launcher for new requests.
