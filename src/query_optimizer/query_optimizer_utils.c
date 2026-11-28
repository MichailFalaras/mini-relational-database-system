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

    PlanNode *node = (PlanNode *) calloc(1, sizeof(PlanNode));
    if (!node) {
        return NULL;
    }

    node->type = type;
    node->estimated_cost = 0;
    node->left = NULL;
    node->right = NULL;
    node->parent = NULL;

    return node;
}

// Sum up the total number of nodes in a plan node subtree
uint32_t plan_node_count(const PlanNode *node, bool *success) {
    if (!success) {
        return 0;
    }

    if (!*success || !node) {
        return 0;
    }

    bool success_left = true;
    bool success_right = true;

    uint32_t left_count = plan_node_count(node->left, &success_left);
    uint32_t right_count = plan_node_count(node->right, &success_right);

    if (!success_left || 
        !success_right || 
        left_count == UINT32_MAX ||
        right_count > UINT32_MAX - left_count - 1) {
        *success = false;
        return 0;
    }

    return 1 + left_count + right_count;
}

/*
 * Ownership contract:
 * A subtree passed to query_plan_set_root() or either attachment
 * helper must be exclusively owned by the caller and must not
 * already belong to another QueryPlan.
 *
 * On success, ownership transfers to the destination QueryPlan.
 * On failure, ownership remains with the caller.
 *
 * All subtrees must be valid, acyclic trees with consistent
 * parent pointers.
 */

// Assign query plan root
bool query_plan_set_root(QueryPlan *plan, PlanNode *root) {
    if (!plan || plan->root || plan->amount_plan_nodes > 0 ||
        !root || root->parent != NULL) {
        printf("query_plan_set_root: Invalid inputs.\n");
        return false;
    }

    bool success = true;
    uint32_t amount_plan_nodes = plan_node_count(root, &success);

    if (!success) {
        printf("query_plan_set_root: Invalid root node count.\n");
        return false;
    }

    plan->root = root;
    plan->amount_plan_nodes = amount_plan_nodes;
    return true;
}

// Check if a node belongs in a plan
bool plan_node_belongs_in_plan(const PlanNode *root, const PlanNode *target) {
    if (!root || !target) {
        return false;
    }

    if (root == target) {
        return true;
    }

    return plan_node_belongs_in_plan(root->left, target) ||
           plan_node_belongs_in_plan(root->right, target);
}

// Attach a node as the left child of another node
bool plan_node_attach_left(QueryPlan *plan, PlanNode *parent, PlanNode *child) {
    if (!plan || !plan->root ||
        !parent || !child || parent == child ||
        (child->parent == parent && parent->right == child) ||
        (parent->left && parent->left != child) ||
        (child->parent && child->parent != parent) ||
        (child->left == parent || child->right == parent)) {
        printf("plan_node_attach_left: Invalid inputs or existing connection between them.\n");
        return false;
    }

    if (!plan_node_belongs_in_plan(plan->root, parent)) {
        printf("plan_node_attach_left: Parent node doesn't belong in the query plan.\n");
        return false;
    }

    if (child->parent == parent && parent->left == child) {
        printf("plan_node_attach_left: Child is already the left child of the parent.\n");
        return true;
    }

    // Detect cyclic paths between the parent and child nodes
    if (query_plan_has_cyclic_path(child, parent)) {
        printf("plan_node_attach_left: Cyclic path exists between parent and child nodes.\n");
        return false;
    }

    bool success = true;
    uint32_t amount_child_nodes = plan_node_count(child, &success);

    if (!success ||
        amount_child_nodes > UINT32_MAX - plan->amount_plan_nodes) {
        printf("plan_node_attach_left: Invalid root node count.\n");
        return false;
    }

    parent->left = child;
    child->parent = parent;
    plan->amount_plan_nodes += amount_child_nodes;

    return true;
}

// Attach a node as the right child of another node
bool plan_node_attach_right(QueryPlan *plan, PlanNode *parent, PlanNode *child) {
    if (!plan || !plan->root || 
        !parent || !child || parent == child || 
        (child->parent == parent && parent->left == child) ||
        (parent->right && parent->right != child) ||
        (child->parent && child->parent != parent) ||
        (child->left == parent || child->right == parent)) {
        printf("plan_node_attach_right: Invalid inputs or existing connection between them.\n");
        return false;
    }

    if (!plan_node_belongs_in_plan(plan->root, parent)) {
        printf("plan_node_attach_right: Parent node doesn't belong in the query plan.\n");
        return false;
    }

    if (child->parent == parent && parent->right == child) {
        printf("plan_node_attach_right: Child is already the right child of the parent.\n");
        return true;
    }

    // Detect cyclic paths between the parent and child nodes
    if (query_plan_has_cyclic_path(child, parent)) {
        printf("plan_node_attach_right: Cyclic path exists between parent and child nodes.\n");
        return false;
    }

    bool success = true;
    uint32_t amount_child_nodes = plan_node_count(child, &success);

    if (!success ||
        amount_child_nodes > UINT32_MAX - plan->amount_plan_nodes) {
        printf("plan_node_attach_right: Invalid root node count.\n");
        return false;
    }

    parent->right = child;
    child->parent = parent;
    plan->amount_plan_nodes += amount_child_nodes;

    return true;
}


// Check for cyclic paths in the plan node tree
bool query_plan_has_cyclic_path(PlanNode *start, PlanNode *end) {
    if (!start || !end) {
        printf("query_plan_has_cyclic_path: Invalid inputs or existing connection between them.\n");
        return false;
    }

    // We found a connection
    if (start == end) {
        return true;
    }

    // Recursively search the left and right paths from the starting node for indirect cycles
    bool has_cycle_left = false;
    bool has_cycle_right = false;

    if (start->left) {
        has_cycle_left = query_plan_has_cyclic_path(start->left, end);
    }

    if (start->right) {
        has_cycle_right = query_plan_has_cyclic_path(start->right, end);
    }

    if (has_cycle_left || has_cycle_right) {
        return true;
    }

    return false;
}

// Deallocate a single PlanNode
void plan_node_free(PlanNode *node) {
    if (!node) {
        return;
    }

    plan_node_free(node->left);
    plan_node_free(node->right);

    switch (node->type) {
        case PLAN_CREATE_INDEX:
            free(node->operation.plan_create_index.column_indexes);
            break;
        
        case PLAN_INDEX_SCAN:
            free(node->operation.plan_index_scan.key_values);
            break;
        
        case PLAN_FILTER:
            free(node->operation.plan_filter.columns);
            break;

        case PLAN_AGGREGATE:
            free(node->operation.plan_aggregate.group_expressions);
            free(node->operation.plan_aggregate.aggregate_expressions);
            break;

        case PLAN_ORDER_BY:
            free(node->operation.plan_order_by.expressions);
            free(node->operation.plan_order_by.types);
            break;
        
        default:
            // Remaining operations borrow their metadata or store values directly inside the PlanNode
            break;
    }

    free(node);
}