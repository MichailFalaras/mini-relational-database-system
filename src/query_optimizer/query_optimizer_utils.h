#ifndef QUERY_OPTIMIZER_UTILS_H_
#define QUERY_OPTIMIZER_UTILS_H_

#include <stdbool.h>
#include <stdint.h>

typedef struct plan_node PlanNode;
typedef enum plan_node_types PlanNodeType;
typedef struct plan_filter Filter;
typedef struct query_plan QueryPlan;


/* ---------- PlanNode Utilities ---------- */

/* Create PlanNode struct and initialize common values. */
PlanNode *plan_node_create(PlanNodeType type);

// Sum up the total number of nodes in a plan node subtree
uint32_t plan_node_count(const PlanNode *node, bool *success);

// Assign query plan root
bool query_plan_set_root(QueryPlan *plan, PlanNode *root);

// Check if a node belongs in a plan
bool plan_node_belongs_in_plan(const PlanNode *root, const PlanNode *target);

// Node connection helpers
bool plan_node_attach_left(QueryPlan *plan, PlanNode *parent, PlanNode *child);

bool plan_node_attach_right(QueryPlan *plan, PlanNode *parent, PlanNode *child);

// Check for cyclic paths in the plan node tree
bool query_plan_has_cyclic_path(PlanNode *start, PlanNode *end);

/* Free PlanNode, its internal objects and nullify pointers. */
void plan_node_free(PlanNode *node);

#endif