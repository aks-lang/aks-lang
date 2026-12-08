// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef AKS_CHOREO_H
#define AKS_CHOREO_H

#include "value.h"
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AKS_CHOREO_MAX_ROLES     8
#define AKS_CHOREO_MAX_ACTIONS   64
#define AKS_CHOREO_MAX_BRANCHES  8
#define AKS_CHOREO_MAX_STMT      64

typedef enum {
    CH_ACT_END = 0,
    CH_ACT_SEND,
    CH_ACT_RECV,
    CH_ACT_SELECT,  /* Decider sends branch label to direct peers */
    CH_ACT_BRANCH   /* Receiver waits for branch label from peer */
} AksChoreoActionKind;

typedef struct AksChoreoAction {
    AksChoreoActionKind kind;
    int  peer_role;
    char label[48];
    char payload_type[24];
    int  next_ip;           /* linear continuation index, or -1 for halt/parent join */
    int  branch_targets[AKS_CHOREO_MAX_BRANCHES];
    char branch_labels[AKS_CHOREO_MAX_BRANCHES][48];
    int  branch_count;
    int  choice_id;
} AksChoreoAction;

typedef struct {
    char            role_name[32];
    AksChoreoAction ops[AKS_CHOREO_MAX_ACTIONS];
    int             op_count;
} AksChoreoEndpoint;

typedef struct {
    int               valid;
    int               deadlock_free;
    int               progress_verified;
    int               knowledge_of_choice_ok;
    char              choreo_name[48];
    char              roles[AKS_CHOREO_MAX_ROLES][32];
    int               role_count;
    AksChoreoEndpoint endpoints[AKS_CHOREO_MAX_ROLES];
    int               states_explored;
    int               messages_executed;
    char              chosen_branch[48];
    char              error_msg[256];
} AksChoreoReport;

/* Parse global choreography DSL, verify MPST knowledge-of-choice + deadlock freedom, project roles */
int AksChoreoCompile(const char *src, AksChoreoReport *report_out);

/* Execute projected endpoint FSMs with typestate verification choosing branch_choice at deciders */
int AksChoreoExecute(const AksChoreoReport *compiled, const char *branch_choice,
                     AksChoreoReport *exec_report_out);

/* Negative safety test: inject an out-of-order / wrong-label message and verify typestate catches it */
int AksChoreoTestTypestateReject(const AksChoreoReport *compiled);

#ifdef __cplusplus
}
#endif

#endif
