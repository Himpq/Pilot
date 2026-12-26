# Pilot AI WB Module (Experimental)

> **Experimental Integration Shell**  
> This directory only holds the Pilot-side UI/config/lifecycle wrapper and backend contract (`ai_wb_backend.h`). Model backends, target address tables, and platform SDK headers are kept outside the repository.

## Build

Provide a compatible private backend/SDK directory via `AI_WB_PRIVATE_DIR`:

```bash
AI_WB_PRIVATE_DIR=/path/to/private-package \
AI_WB_TARGET=a6700_fw200 \
./build.sh
```
