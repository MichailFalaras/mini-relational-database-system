#include <stdio.h>
#include <stdlib.h>
#include "../../include/query_optimizer.h"
#include "query_optimizer_utils.h"
#include "../../include/ast.h"
#include "../../include/semantic_binder.h"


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

// Construct a QueryPlan from the AST and the semantic binder's output
QueryPlan *query_plan_build(ASTNode *root, BoundStatement *bound_output) {
    if (!root || root->type < AST_SELECT || root->type > AST_DROP_INDEX) {
        printf("query_plan_build: Invalid AST root node.\n");
        return NULL;
    }

    if (!bound_output || 
        bound_output->type <= BOUND_STATEMENT_NONE || 
        bound_output->type > BOUND_STATEMENT_DROP_INDEX) {
        printf("query_plan_build: Invalid semantic binder output.\n");
        return NULL;
    }

    PlanNodeCreationContext context = {
        .root = root,
        .bound_output = bound_output
    };

    if (!plan_context_matches_statement(&context)) {
        printf("query_plan_build: AST and bound statement mismatch.\n");
        return NULL;
    }

    QueryPlan *plan = query_plan_init();

    if (!plan) {
        return NULL;
    }

    // TODO: Switch with multiple plan_node_create() calls according to the query type
    bool success = false;

    switch (root->type) {
        case AST_SELECT:
            success = build_plan_select(plan, &context);
            break;

        case AST_INSERT:
            success = build_plan_insert(plan, &context);
            break;

        case AST_UPDATE:
            success = build_plan_update(plan, &context);
            break;

        case AST_DELETE:
            success = build_plan_delete(plan, &context);
            break;

        case AST_CREATE_TABLE:
        case AST_DROP_TABLE:
        case AST_ALTER_TABLE:
        case AST_TRUNCATE_TABLE:
        case AST_CREATE_INDEX:
        case AST_DROP_INDEX:
            success = build_ddl_plan(plan, &context);
            break;

        default:
            break;
    }

    if (!success || !plan->root) {
        query_plan_free(plan);
        return NULL;
    }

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