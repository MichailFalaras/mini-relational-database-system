#include <stdio.h>
#include <stdlib.h>
#include "../../include/query_optimizer.h"
#include "query_optimizer_utils.h"

/* Allocate QueryPlan. */
QueryPlan *query_plan_init() {
    QueryPlan *plan = (QueryPlan *) calloc(1, sizeof(QueryPlan));
    if (!plan) {
        printf("query_plan_init: Error allocating memory for query plan.");
        return NULL;
    }

    plan->root = NULL;
    plan->amount_plan_nodes = 0;

    return plan;
}

// Deallocate QueryPlan by freeing the tree structure of PlanNodes in post-order traversal
void query_plan_free(QueryPlan *plan) {
    if (!plan) {
        return;
    }

    plan_node_free(plan->root);
    free(plan);
}