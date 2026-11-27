#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include "../../include/query_optimizer.h"
#include "../../include/schema.h"
#include "../../include/constraints.h"
#include "../../include/index.h"
#include "../../include/expressions.h"

/* Create PlanNode struct and initialize common values. */
PlanNode *plan_node_create(PlanNodeType type) {
    if (type < PLAN_CREATE_TABLE || type > PLAN_OFFSET) {
        return NULL;
    }

    PlanNode *plan_node = (PlanNode *) calloc(1, sizeof(PlanNode));
    if (!plan_node) {
        return NULL;
    }

    plan_node->type = type;
    plan_node->estimated_cost = 0;
    plan_node->left = NULL;
    plan_node->right = NULL;

    return plan_node;
}

 // Deallocate a single PlanNode
void plan_node_free(PlanNode *plan_node) {
    if (!plan_node) {
        return;
    }

    plan_node_free(plan_node->left);
    plan_node_free(plan_node->right);

    switch (plan_node->type) {
        case PLAN_CREATE_INDEX:
            free(plan_node->operation.plan_create_index.column_indexes);
            break;
        
        case PLAN_INDEX_SCAN:
            free(plan_node->operation.plan_index_scan.key_values);
            break;
        
        case PLAN_FILTER:
            free(plan_node->operation.plan_filter.columns);
            break;

        case PLAN_AGGREGATE:
            free(plan_node->operation.plan_aggregate.group_expressions);
            free(plan_node->operation.plan_aggregate.aggregate_expressions);
            break;

        case PLAN_ORDER_BY:
            free(plan_node->operation.plan_order_by.expressions);
            free(plan_node->operation.plan_order_by.types);
            break;
        
        default:
            // Remaining operations borrow their metadata or store values directly inside the PlanNode
            break;
    }

    free(plan_node);
}