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
typedef enum operator_type OperatorType;

typedef enum index_predicate_type IndexPredicateType;
typedef struct index_predicate_term IndexPredicateTerm;
typedef struct index_scan_selection IndexScanSelection;


/* ---------- Index Scan Selection Metadata & Utilities ---------- */


typedef struct index_predicate_collection {
    IndexPredicateTerm *terms;
    uint32_t count;
    uint32_t capacity;
} IndexPredicateCollection;

typedef enum column_bounds_status {
    COLUMN_BOUNDS_OK,
    COLUMN_BOUNDS_EMPTY,
    COLUMN_BOUNDS_ERROR
} ColumnBoundsStatus;

// Record a column's equality or lower and/or upper bounds (Borrowed pointers)
typedef struct index_column_bounds {
    const IndexPredicateTerm *equality;
    const IndexPredicateTerm *lower;
    const IndexPredicateTerm *upper;

    bool is_null;
    bool is_not_null;
} IndexColumnBounds;

typedef enum index_selection_status {
    INDEX_SELECTION_FOUND,
    INDEX_SELECTION_NO_INDEX,
    INDEX_SELECTION_EMPTY,
    INDEX_SELECTION_ERROR
} IndexSelectionStatus;


// Append a new predicate term to the collection
bool index_predicate_append(IndexPredicateCollection *collection, uint32_t column_index,
    IndexPredicateType type, const ExpressionNode *value);

// Deallocate helper collection
void index_predicate_collection_free(IndexPredicateCollection *collection);

// Deallocate index scan helper
void index_scan_selection_free(IndexScanSelection *selection);

// Normalize expressions to the format: column OP value, before storing them in the collection
OperatorType reverse_comparison_operator(OperatorType op);

// Convert normalized operator types to predicate types
bool operator_to_index_predicate(OperatorType op, IndexPredicateType *result);

// Extract and validate a bound column index
bool extract_scan_column(const ExpressionNode *expr, const Table *table, uint32_t *column_index);

// Validate that a literal is non-NULL
bool is_non_null_literal(const ExpressionNode *expr);

// Recursively collect the indexable predicates from the WHERE predicate 
bool collect_indexable_predicates(const Table *table, const ExpressionNode *predicate,
    IndexPredicateCollection *collection);

// Find a column's equality term or lower and/or upper bounds in a range
ColumnBoundsStatus find_column_bounds(const IndexPredicateCollection *collection, uint32_t column_index, 
    IndexColumnBounds *bounds);
    
// Return matching index that will be used by the Index Scan node
IndexSelectionStatus select_matching_index(const Table *table, IndexPredicateCollection *collection,
    IndexScanSelection *selection);

/* ---------- QueryPlan Creation utilities ---------- */

bool build_plan_select(QueryPlan *plan, PlanNodeCreationContext *context);

bool build_plan_insert(QueryPlan *plan, PlanNodeCreationContext *context);

bool build_plan_update(QueryPlan *plan, PlanNodeCreationContext *context);

bool build_plan_delete(QueryPlan *plan, PlanNodeCreationContext *context);

bool build_plan_ddl(QueryPlan *plan, PlanNodeCreationContext *context);

bool build_plan_scan(QueryPlan *plan, PlanNode *parent, Table *table, ExpressionNode *predicate,
    PlanNodeCreationContext *context);


/* ---------- QueryPlan Creation utilities ---------- */

// Finds an index compatible with an ordered set of columns
Index *find_index_for_columns(const Table *table, const uint32_t *column_ids, uint32_t num_columns,
    bool *is_exact);

// Analyzes an expression and constructs an access-path PlanNode
PlanNode *choose_access_path(Table *table, ExpressionNode *predicate, PlanNodeCreationContext *context);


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

bool plan_node_init_index_scan(PlanNode *node, Table *table, const IndexScanSelection *selection,
    uint32_t relation_index);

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