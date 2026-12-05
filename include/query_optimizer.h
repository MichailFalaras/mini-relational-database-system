#ifndef QUERY_OPTIMIZER_H_
#define QUERY_OPTIMIZER_H_

#include <stdint.h>
#include <stdbool.h>

typedef struct database Database;
typedef struct table Table;
typedef struct schema Schema;
typedef struct column Column;
typedef struct constraint Constraint;
typedef struct index Index;
typedef struct expression_node ExpressionNode;
typedef struct row Row;
typedef struct statement Statement;

typedef struct ast_create_table CreateTableNode;
typedef struct bound_projection BoundProjection;
typedef struct bound_insert_value BoundInsertValue;
typedef struct bound_update_value BoundUpdateValue;
typedef struct ast_alter_table AlterTableNode;
typedef struct bound_statement BoundStatement;
typedef struct abstract_syntax_tree_node ASTNode;
typedef struct ast_join JoinNode;
typedef struct ast_order_by OrderByNode;

/* Operation Types. */
typedef enum plan_node_types {
    PLAN_CREATE_TABLE,
    PLAN_DROP_TABLE,
    PLAN_TRUNCATE_TABLE,
    PLAN_ALTER_TABLE,
    
    PLAN_CREATE_INDEX,
    PLAN_DROP_INDEX,

    PLAN_SEQ_SCAN,
    PLAN_INDEX_SCAN,
    PLAN_FILTER,
    PLAN_PROJECT,
    PLAN_JOIN,
    
    PLAN_INSERT,
    PLAN_UPDATE,
    PLAN_DELETE,

    PLAN_AGGREGATE,
    PLAN_ORDER_BY,
    PLAN_LIMIT,
    PLAN_OFFSET
} PlanNodeType;

/* Help Struct for JOIN Projection. */
typedef struct projection_column {
    Table *table;
    uint32_t relation_index;
    uint32_t column_index;
} ProjectionColumn;

/* Operation-Specific Data. */
typedef struct plan_create_table {
    CreateTableNode *definition; // Borrowed AST node pointer
} CreateTable;

typedef struct plan_drop_table {
    Table *table;
} DropTable;

typedef struct plan_truncate_table {
    Table *table;
} TruncateTable;

typedef struct plan_alter_table {
    Table *table;                 // Borrowed from database
    AlterTableNode *definition;   // Borrowed from AST
    const Schema *result_schema;  // Borrowed from BoundAlterTable
} AlterTable;

typedef struct plan_create_index {
    Table *table;                 // Borrowed
    char index_name[64];
    uint32_t *column_indexes;     // Owned copy
    uint32_t num_columns;
} CreateIndex;

typedef struct plan_drop_index {
    Table *table;
    // primary or secondary, that's why its kept a pointer
    Index *index;
} DropIndex;

typedef struct plan_seq_scan {
    Table *table;            // Borrowed
    uint32_t relation_index; // Relation occurrence in the query
} SeqScan;

/* ---------- Index Scan Metadata ---------- */

typedef enum index_predicate_type {
    INDEX_PRED_EQ,
    INDEX_PRED_LT,
    INDEX_PRED_LTE,
    INDEX_PRED_GT,
    INDEX_PRED_GTE,
    INDEX_PRED_IS_NULL,
    INDEX_PRED_IS_NOT_NULL
} IndexPredicateType;

typedef struct index_predicate_term {
    uint32_t column_index;
    IndexPredicateType type;

    // NULL for IS NULL and IS NOT NULL.
    // Otherwise points to an existing literal expression.
    const ExpressionNode *value;
} IndexPredicateTerm;

typedef struct index_scan_selection {
    Index *index; // Borrowed

    // Equality prefix in index-key order
    IndexPredicateTerm *equality_terms;
    uint32_t num_equality_terms;

    // Range metadata
    bool has_range;
    uint32_t range_column_index;

    bool has_lower_bound;
    IndexPredicateTerm lower_bound;

    bool has_upper_bound;
    IndexPredicateTerm upper_bound;

    bool is_not_null_range;

    // Whether equality-like predicates constrain
    // the complete index key
    bool is_exact;
} IndexScanSelection;


typedef struct plan_index_scan {
    Table *table;                   // Borrowed
    uint32_t relation_index;        // Relation occurrence

    IndexScanSelection selection;   // Owned metadata
} IndexScan;

/* WHERE Condition */
typedef struct plan_filter {
    ExpressionNode *expression;
    // Direct access to columns used in expression
    ProjectionColumn *columns;
    uint32_t amount_columns;
} Filter;

/* SELECT Columns */
typedef struct plan_project {
    const BoundProjection *projection; // Borrowed pointer
} Project;

typedef enum plan_join_types {
    PLAN_JOIN_INNER,
    PLAN_JOIN_LEFT,
    PLAN_JOIN_RIGHT,
    PLAN_JOIN_OUTER
} PlanJoinType;

typedef struct plan_join {
    PlanJoinType join_type;
    ExpressionNode *condition; // Borrowed AST expression
} Join;

typedef struct plan_insert {
    Table *table;                       // Borrowed
    const BoundInsertValue *values;     // Borrowed from binder
    uint32_t num_values;
} Insert;

typedef struct plan_update {
    Table *table;                      // Borrowed
    const BoundUpdateValue *values;    // Borrowed from binder
    uint32_t num_values;
} Update;

typedef struct plan_delete {
    Table *table; // Borrowed
} Delete;

typedef struct plan_aggregate {
    ExpressionNode **group_expressions;
    uint32_t num_group_expressions;
    ExpressionNode **aggregate_expressions;
    uint32_t num_aggregate_expressions;
} Aggregate;

typedef enum plan_order_by_types {
    PLAN_ORDER_BY_ASC,
    PLAN_ORDER_BY_DESC
} PlanOrderByType;

typedef struct plan_order_by {
    ExpressionNode **expressions; // Owned array of borrowed pointers
    PlanOrderByType *types;       // Owned array
    uint32_t num_expressions;
} OrderBy;

typedef struct plan_limit {
    uint32_t limit;
} Limit;

typedef struct plan_offset {
    uint32_t offset;
} Offset;

/* Plan Nodes containing:
 * type: operation type of plan node
 * estimated_cost: estimated cost of plan node's operation
 * union operation: operation specific structs holding important data for each operation
 * left, right: pointers to potentially 2 children plan nodes of the current plan node
 *              If the node has 1 child, the left pointer will be used 
 * parent: pointer to parent node */
typedef struct plan_node {
    PlanNodeType type;
    double estimated_cost;
    union {
        CreateTable plan_create_table;
        DropTable plan_drop_table;
        TruncateTable plan_truncate_table;
        AlterTable plan_alter_table;
        CreateIndex plan_create_index;
        DropIndex plan_drop_index;
        SeqScan plan_seq_scan;
        IndexScan plan_index_scan;
        Filter plan_filter;
        Project plan_project;
        Join plan_join;
        Insert plan_insert;
        Update plan_update;
        Delete plan_delete;
        Aggregate plan_aggregate;
        OrderBy plan_order_by;
        Limit plan_limit;
        Offset plan_offset;
    } operation;

    struct plan_node *left;
    struct plan_node *right;
    struct plan_node *parent;
} PlanNode;

/* Query Plan containing: 
 * root: root of Plan Nodes tree structure
 * amount_plan_nodes: amount of plan nodes. */
typedef struct query_plan {
    PlanNode *root;
    uint32_t amount_plan_nodes;
} QueryPlan;


// Plan node creation context that provides everything a type-specific 
// plan node initialization helper needs
typedef struct plan_node_creation_context {
    const BoundStatement *bound_output;
    ASTNode *root;

    union {
        struct {
            uint32_t relation_index;
        } seq_scan;

        struct {
            uint32_t relation_index;

            // Borrowed during plan node initialization
            const IndexScanSelection *selection;
        } index_scan;

        struct {
            ExpressionNode *predicate;
            ProjectionColumn *columns;
            uint32_t num_columns;
        } filter;

        struct {
            const JoinNode *join;
        } join;

        struct {
            ExpressionNode *const *group_expressions;
            uint32_t num_group_expressions;
            ExpressionNode *const *aggregate_expressions;
            uint32_t num_aggregate_expressions;
        } aggregate;

        struct {
            const OrderByNode *order_by;
        } order_by;
    } operation;
} PlanNodeCreationContext;


extern QueryPlan *query_plan_init();

// Construct a QueryPlan from the AST and the semantic binder's output
extern QueryPlan *query_plan_build(ASTNode *root, BoundStatement *bound_output);

extern void query_plan_free(QueryPlan *query_plan);

#endif