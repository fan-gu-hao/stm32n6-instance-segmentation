#ifndef PROJECT_PERF_CONFIG_H
#define PROJECT_PERF_CONFIG_H

/* Set either switch independently in the compiler definitions for A/B tests. */
#ifndef PROJECT_OVERLAP_CAPTURE
#define PROJECT_OVERLAP_CAPTURE 1
#endif
#ifndef PROJECT_FRAME_DIAGNOSTICS
#define PROJECT_FRAME_DIAGNOSTICS 0
#endif

#if (PROJECT_OVERLAP_CAPTURE != 0 && PROJECT_OVERLAP_CAPTURE != 1) || \
    (PROJECT_FRAME_DIAGNOSTICS != 0 && PROJECT_FRAME_DIAGNOSTICS != 1)
#error "Project performance switches must be 0 or 1"
#endif

#endif
