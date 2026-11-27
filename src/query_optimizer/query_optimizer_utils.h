#ifndef QUERY_OPTIMIZER_UTILS_H_
#define QUERY_OPTIMIZER_UTILS_H_

#include <stdbool.h>

typedef struct plan_node PlanNode;
typedef enum plan_node_types PlanNodeType;
typedef struct plan_filter Filter;

/* ---------- PlanNode Utilities ---------- */

/* Create PlanNode struct and initialize common values. */
PlanNode *plan_node_create(PlanNodeType type);

/* Free PlanNode, its internal objects and nullify pointers. */
void plan_node_free(PlanNode *plan_node);

#endif