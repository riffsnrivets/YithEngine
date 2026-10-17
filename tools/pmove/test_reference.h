/* Test-only entry point for the separately extracted GPL reference functions. */
#ifndef TEST_REFERENCE_H
#define TEST_REFERENCE_H
#include "zero_pmove.h"
void reference_move(zpm_state_t *,const zpm_cmd_t *,const zpm_params_t *,zpm_trace_fn,zpm_contents_fn,void *);
#endif
