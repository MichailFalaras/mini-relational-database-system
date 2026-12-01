#ifndef QUERY_OPTIMIZER_UTILS_H_
#define QUERY_OPTIMIZER_UTILS_H_

#include <stdbool.h>
#include <stdint.h>

typedef struct plan_node PlanNode;
typedef enum plan_node_types PlanNodeType;
typedef struct plan_filter Filter;
typedef struct query_plan QueryPlan;
typedef struct plan_node_creation_context PlanNodeCreationContext;

typedef struct bound_projection BoundProjection;
typedef struct bound_insertion_values BoundInsertionValues;
typedef struct bound_update_values BoundUpdateValues;
typedef struct bound_delete_values BoundDeleteValues;
typedef struct bound_create_table BoundCreateTable;
typedef struct bound_drop_table BoundDropTable;
typedef struct bound_truncate_table BoundTruncateTable;
typedef struct bound_alter_table BoundAlterTable;
typedef struct bound_create_index BoundCreateIndex;
typedef struct bound_drop_index BoundDropIndex;
typedef struct ast_join JoinNode;
typedef struct projection_column ProjectionColumn;
typedef struct ast_order_by OrderByNode;
typedef struct ast_limit LimitNode;
typedef struct ast_offset OffsetNode;

typedef struct table Table;
typedef struct index Index;
typedef struct expression_node ExpressionNode;

/* ---------- QueryPlan Creation utilities ---------- */

bool build_plan_select(QueryPlan *plan, PlanNodeCreationContext *context);

bool build_plan_insert(QueryPlan *plan, PlanNodeCreationContext *context);

bool build_plan_update(QueryPlan *plan, PlanNodeCreationContext *context);

bool build_plan_delete(QueryPlan *plan, PlanNodeCreationContext *context);

bool build_ddl_plan(QueryPlan *plan, PlanNodeCreationContext *context);


/* ---------- PlanNode Creation & Validation utilities ---------- */

// Create PlanNode struct and initialize common values
PlanNode *plan_node_create(PlanNodeType type, const PlanNodeCreationContext *context);

// Validate that the semantic output type matches the AST root type
bool plan_context_matches_statement(const PlanNodeCreationContext *context);

// Filter-specific validation of projected columns in SELECT
bool plan_filter_columns_match_projection(const BoundProjection *projection,
    const ProjectionColumn *columns, uint32_t num_columns);

// Filter-specific validation of columns in UPDATE/DELETE
bool plan_filter_columns_match_table(const Table *table, const ProjectionColumn *columns,
    uint32_t num_columns);


/* ---------- PlanNode Operation-specific Initializers ---------- */

bool plan_node_init_projection(PlanNode *node, const BoundProjection *bound_projection);

bool plan_node_init_insert(PlanNode *node, const BoundInsertionValues *bound_insertion_values);

bool plan_node_init_update(PlanNode *node, const BoundUpdateValues *bound_update_values);

bool plan_node_init_delete(PlanNode *node, const BoundDeleteValues *bound_delete_values);

bool plan_node_init_create_table(PlanNode *node, const BoundCreateTable *bound_create_table);

bool plan_node_init_drop_table(PlanNode *node, const BoundDropTable *bound_drop_table);

bool plan_node_init_truncate_table(PlanNode *node, const BoundTruncateTable *bound_truncate_table);

bool plan_node_init_alter_table(PlanNode *node, const BoundAlterTable *bound_alter_table);

bool plan_node_init_create_index(PlanNode *node, const BoundCreateIndex *bound_create_index);

bool plan_node_init_drop_index(PlanNode *node, const BoundDropIndex *bound_drop_index);

bool plan_node_init_seq_scan(PlanNode *node, Table *table, uint32_t relation_index);

bool plan_node_init_index_scan(PlanNode *node, Table *table, Index *index,
    ExpressionNode *const *key_values, uint32_t num_key_values, uint32_t relation_index);

bool plan_node_init_join(PlanNode *node, const JoinNode *join);

bool plan_node_init_filter(PlanNode *node, ExpressionNode *expression, const ProjectionColumn *columns,
    uint32_t num_columns);

bool plan_node_init_aggregate(PlanNode *node, ExpressionNode *const *group_expressions,
    uint32_t num_group_expressions, ExpressionNode *const *aggregate_expressions,
    uint32_t num_aggregate_expressions);

bool plan_node_init_order_by(PlanNode *node, const OrderByNode *order_by);

bool plan_node_init_limit(PlanNode *node, const LimitNode *limit);

bool plan_node_init_offset(PlanNode *node, const OffsetNode *offset);


/* ---------- PlanNode utilities ---------- */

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
bool plan_node_is_reachable(PlanNode *start, PlanNode *end);

/* Free PlanNode, its internal objects and nullify pointers. */
void plan_node_free(PlanNode *node);

#endif