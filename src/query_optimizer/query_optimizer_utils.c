#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include "query_optimizer_utils.h"
#include "../../include/query_optimizer.h"
#include "../../include/schema.h"
#include "../../include/constraints.h"
#include "../../include/index.h"
#include "../../include/expressions.h"
#include "../../include/semantic_binder.h"
#include "../../include/ast.h"
#include "../../include/table.h"


/* ---------- Index Scan Selection Metadata & Utilities ---------- */

// Append a new predicate term to the collection
bool index_predicate_append(IndexPredicateCollection *collection, uint32_t column_index,
    IndexPredicateType type, const ExpressionNode *value) {
    if (!collection || type < INDEX_PRED_EQ || type > INDEX_PRED_IS_NOT_NULL) {
        return false;
    }

    if (type != INDEX_PRED_IS_NULL && type != INDEX_PRED_IS_NOT_NULL && !value) {
        return false;
    }

    // Extend collection of predicates if capacity is full
    if (collection->count == collection->capacity) {
        uint32_t new_capacity = collection->capacity == 0 ? 8 : collection->capacity * 2;

        if (new_capacity < collection->capacity ||
            (size_t)new_capacity > SIZE_MAX / sizeof(IndexPredicateTerm)) {
            return false;
        }

        IndexPredicateTerm *new_terms = (IndexPredicateTerm *) realloc(
            collection->terms,
            (size_t)new_capacity * sizeof(IndexPredicateTerm)
        );

        if (!new_terms) {
            return false;
        }

        collection->terms = new_terms;
        collection->capacity = new_capacity;
    }

    collection->terms[collection->count++] = (IndexPredicateTerm) {
        .column_index = column_index,
        .type = type,
        .value = value
    };

    return true;
}

// Deallocate helper collection
void index_predicate_collection_free(IndexPredicateCollection *collection) {
    if (!collection) {
        return;
    }

    free(collection->terms);
    *collection = (IndexPredicateCollection) {0};
}

// Deallocate index scan helper
void index_scan_selection_free(IndexScanSelection *selection) {
    if (!selection) {
        return;
    }

    free(selection->equality_terms);
    *selection = (IndexScanSelection){0};
}


// Normalize expressions to the format: column OP value, before storing them in the collection
OperatorType reverse_comparison_operator(OperatorType op) {
    switch (op) {
        case OP_EQ:  return OP_EQ;
        case OP_LT:  return OP_GT;
        case OP_LTE: return OP_GTE;
        case OP_GT:  return OP_LT;
        case OP_GTE: return OP_LTE;
        default:     return OP_ERROR;
    }
}

// Convert normalized operator types to predicate types
bool operator_to_index_predicate(OperatorType op, IndexPredicateType *result) {
    if (!result) {
        return false;
    }

    switch (op) {
        case OP_EQ:
            *result = INDEX_PRED_EQ;
            return true;

        case OP_LT:
            *result = INDEX_PRED_LT;
            return true;

        case OP_LTE:
            *result = INDEX_PRED_LTE;
            return true;

        case OP_GT:
            *result = INDEX_PRED_GT;
            return true;

        case OP_GTE:
            *result = INDEX_PRED_GTE;
            return true;

        default:
            return false;
    }
}

// Extract and validate a bound column index
bool extract_scan_column(const ExpressionNode *expr, const Table *table, uint32_t *column_index) {
    if (!expr || expr->type != EXPR_COLUMN_REF || !table || !table->table_schema || !column_index) {
        return false;
    }

    const ColumnRef *column = &expr->expression_data.column_value;

    if (column->relation_index != 0 || column->column_index < 0 ||
        (uint32_t)column->column_index >= table->table_schema->num_columns) {
        return false;
    }

    *column_index = (uint32_t)column->column_index;
    return true;
}

// Validate that a literal is non-NULL
bool is_non_null_literal(const ExpressionNode *expr) {
    if (!expr || expr->type != EXPR_LITERAL) {
        return false;
    }

    const Literal *literal = &expr->expression_data.literal_value;

    return !literal->is_untyped_null &&
           literal->literal &&
           !literal->literal->null_val;
}

// Recursively collect the indexable predicates from the WHERE predicate 
bool collect_indexable_predicates(const Table *table, const ExpressionNode *predicate,
    IndexPredicateCollection *collection) {
    if (!table || !predicate || !collection) {
        return false;
    }

    switch (predicate->type) {

        case EXPR_BINARY: {
            const Binary *binary = &predicate->expression_data.binary_expr;

            const ExpressionNode *left = binary->left_operand;
            const ExpressionNode *right = binary->right_operand;

            if (!left || !right) {
                return false;
            }

            // AND: both conditions must hold
            // Therefore, both subtrees can be analyzed safely
            if (binary->op == OP_AND) {
                return collect_indexable_predicates(table, left, collection) &&
                       collect_indexable_predicates(table, right, collection);
            }

            // OR: neither individual branch is necessarily true
            // Ignore the whole subtree for index extraction
            if (binary->op == OP_OR) {
                return true;
            }

            // Reject unsupported operators, such as !=
            IndexPredicateType predicate_type = {0};

            if (!operator_to_index_predicate(binary->op, &predicate_type)) {
                return true;
            }

            const ExpressionNode *column_expr = NULL;
            const ExpressionNode *literal_expr = NULL;

            if (left->type == EXPR_COLUMN_REF && right->type == EXPR_LITERAL) {
                column_expr = left;
                literal_expr = right;
            }
            else if (left->type == EXPR_LITERAL && right->type == EXPR_COLUMN_REF) {
                column_expr = right;
                literal_expr = left;

                // Reverse comparison direction.
                OperatorType reversed = reverse_comparison_operator(binary->op);

                if (!operator_to_index_predicate(reversed, &predicate_type)) {
                    return true;
                }
            }
            else {
                return true;
            }

            uint32_t column_index = 0;

            if (!extract_scan_column(column_expr, table, &column_index)) {
                return true;
            }

            if (!is_non_null_literal(literal_expr)) {
                return true;
            }

            return index_predicate_append(collection, column_index, predicate_type, literal_expr);
        }

        case EXPR_BETWEEN: {
            const Between *between = &predicate->expression_data.between_expr;

            if (!between->operand || !between->lower || !between->upper) {
                return false;
            }

            uint32_t column_index = 0;

            if (!extract_scan_column(between->operand, table, &column_index)) {
                return true;
            }

            if (!is_non_null_literal(between->lower) ||
                !is_non_null_literal(between->upper)) {
                return true;
            }

            // BETWEEN is inclusive on both ends.
            if (!index_predicate_append(collection, column_index, INDEX_PRED_GTE, between->lower)) {
                return false;
            }

            return index_predicate_append(collection, column_index, INDEX_PRED_LTE, between->upper);
        }

        case EXPR_IS_NULL: {
            const IsNull *is_null = &predicate->expression_data.is_null_expr;

            uint32_t column_index = 0;

            if (!extract_scan_column(is_null->operand, table, &column_index)) {
                return true;
            }

            return index_predicate_append(collection, column_index, INDEX_PRED_IS_NULL, NULL);
        }

        case EXPR_IS_NOT_NULL: {
            const IsNotNull *is_not_null = &predicate->expression_data.is_not_null_expr;

            uint32_t column_index = 0;

            if (!extract_scan_column(is_not_null->operand, table, &column_index)) {
                return true;
            }

            return index_predicate_append(collection, column_index, INDEX_PRED_IS_NOT_NULL, NULL);
        }

        // NOT, IN, functions, standalone literals, etc.
        // Leave these for PLAN_FILTER.
        default:
            return true;
    }
}

// Find a column's equality term or lower and/or upper bounds in a range
ColumnBoundsStatus find_column_bounds(const IndexPredicateCollection *collection, uint32_t column_index, 
    IndexColumnBounds *bounds) {
    if (!collection || !bounds ||
        (collection->count > 0 && !collection->terms)) {
        return COLUMN_BOUNDS_ERROR;
    }

    *bounds = (IndexColumnBounds) {0};

    // Initially, look for an equality or IS NULL predicate
    for (uint32_t i = 0; i < collection->count; i++) {
        const IndexPredicateTerm *term = &collection->terms[i];

        if (term->column_index != column_index) {
            continue;
        }

        switch (term->type) {
            case INDEX_PRED_EQ:
                if (!bounds->equality) {
                    bounds->equality = term;
                }
                break;

            case INDEX_PRED_IS_NULL:
                bounds->is_null = true;
                break;

            case INDEX_PRED_IS_NOT_NULL:
                bounds->is_not_null = true;
                break;

            case INDEX_PRED_GT:
            case INDEX_PRED_GTE: {
                if (!bounds->lower) {
                    bounds->lower = term;
                    break;
                }

                const Value *old_value = bounds->lower->value->expression_data.literal_value.literal;
                const Value *new_value = term->value->expression_data.literal_value.literal;

                int comparison;

                if (!value_compare(old_value, new_value, &comparison)) {
                    return COLUMN_BOUNDS_ERROR;
                }

                // Select the larger lower bound among the current and the new lower bound
                if (comparison < 0 ||
                    (comparison == 0 && term->type == INDEX_PRED_GT &&
                    bounds->lower->type == INDEX_PRED_GTE)) {
                    bounds->lower = term;
                }
                break;
            }

            case INDEX_PRED_LT:
            case INDEX_PRED_LTE: {
                if (!bounds->upper) {
                    bounds->upper = term;
                    break;
                }

                const Value *old_value = bounds->upper->value->expression_data.literal_value.literal;
                const Value *new_value = term->value->expression_data.literal_value.literal;

                int comparison;

                if (!value_compare(old_value, new_value, &comparison)) {
                    return COLUMN_BOUNDS_ERROR;
                }

                // Select the smaller upper bound among the current and the new upper bound
                if (comparison > 0 ||
                    (comparison == 0 && term->type == INDEX_PRED_LT &&
                    bounds->upper->type == INDEX_PRED_LTE)) {
                    bounds->upper = term;
                }
                break;
            }

            default:
                break;
        }    
    }

    if (bounds->lower && bounds->upper) {
        const Value *lower = bounds->lower->value->expression_data.literal_value.literal;
        const Value *upper = bounds->upper->value->expression_data.literal_value.literal;

        int comparison = 0;

        if (!value_compare(lower, upper, &comparison)) {
            return COLUMN_BOUNDS_ERROR;
        }

        bool lower_exclusive = bounds->lower->type == INDEX_PRED_GT;
        bool upper_exclusive = bounds->upper->type == INDEX_PRED_LT;

        if (comparison > 0 ||
            (comparison == 0 && (lower_exclusive || upper_exclusive))) {
            return COLUMN_BOUNDS_EMPTY;
        }
    }

    return COLUMN_BOUNDS_OK;
}

// Return matching index that will be used by the Index Scan node
IndexSelectionStatus select_matching_index(const Table *table, IndexPredicateCollection *collection,
    IndexScanSelection *selection) {
    if (!table || !table->table_schema || !table->primary_index ||
        (table->total_secondary_indexes > 0 && !table->secondary_indexes) ||
        table->total_secondary_indexes > MAX_INDEXES ||
        !collection || !selection || (collection->count > 0 && !collection->terms)) {
        return INDEX_SELECTION_ERROR;
    }

    // Require an initially empty output.
    if (selection->index || selection->equality_terms ||
        selection->num_equality_terms != 0 ||
        selection->has_range) {
        return INDEX_SELECTION_ERROR;
    }

    if (collection->count == 0) {
        return INDEX_SELECTION_NO_INDEX;
    }

    Index *best_index = NULL;
    uint32_t best_equality_columns = 0;
    bool best_has_range = false;


    // Identify the preferred index for scanning
    for (uint32_t i = 0; i <= table->total_secondary_indexes; i++) {
        Index *index = (i == 0) ? table->primary_index : table->secondary_indexes[i - 1];

        if (!index || !index->key || !index->key->column_index_array ||
            index->key->num_columns == 0) {
            return INDEX_SELECTION_ERROR;
        }

        uint32_t equality_columns = 0;
        bool has_range = false;

        // Traverse the index key's columns in order
        for (uint32_t j = 0; j < index->key->num_columns; j++) {
            uint32_t column_index = index->key->column_index_array[j];

            IndexColumnBounds bounds = {0};

            ColumnBoundsStatus status = find_column_bounds(collection, column_index, &bounds);

            if (status == COLUMN_BOUNDS_ERROR) {
                return INDEX_SELECTION_ERROR;
            }

            if (status == COLUMN_BOUNDS_EMPTY) {
                return INDEX_SELECTION_EMPTY;
            }

            // Equality or IS NULL allows searching the next key column
            if (bounds.equality || bounds.is_null) {
                equality_columns++;
                continue;
            }
            
            // Range conditions stop the leading-key matching process
            if (bounds.lower || bounds.upper || bounds.is_not_null) {
                has_range = true;
                break;
            }

            // No matching predicate for this key column
            break;
        }

        // No usable leading column index
        if (equality_columns == 0 && !has_range) {
            continue;
        }
    
        // Heuristic rules:
        // i) Prefer more equality-prefix columns
        // ii) On ties, prefer an additional range condition
        if (!best_index ||
            equality_columns > best_equality_columns || 
            (equality_columns == best_equality_columns && has_range && !best_has_range)) {
            
            best_index = index;
            best_equality_columns = equality_columns;
            best_has_range = has_range;
        }
    }  

    if (!best_index) {
        return INDEX_SELECTION_NO_INDEX;
    }

    // Populate the chosen index's metadata
    IndexScanSelection candidate = {0};
    
    candidate.index = best_index;
    candidate.num_equality_terms = best_equality_columns;

    if (best_equality_columns > 0) {
        candidate.equality_terms = 
            (IndexPredicateTerm *) calloc(best_equality_columns, sizeof(IndexPredicateTerm));

        if (!candidate.equality_terms) {
            return INDEX_SELECTION_ERROR;
        }
    }

    // Revisit each equality-prefix column in index order
    for (uint32_t j = 0; j < best_equality_columns; j++) {
        uint32_t column_index = best_index->key->column_index_array[j];

        IndexColumnBounds bounds = {0};

        if (find_column_bounds(collection, column_index, &bounds) != COLUMN_BOUNDS_OK) {
            index_scan_selection_free(&candidate);
            return INDEX_SELECTION_ERROR;
        }

        if (bounds.equality) {
            candidate.equality_terms[j] = *bounds.equality;
        }
        else if (bounds.is_null) {
            candidate.equality_terms[j] =
                (IndexPredicateTerm) {
                    .column_index = column_index,
                    .type = INDEX_PRED_IS_NULL,
                    .value = NULL
                };
        }
        else {
            index_scan_selection_free(&candidate);
            return INDEX_SELECTION_ERROR;
        }
    }

    // The range, if present, follows the equality prefix
    if (best_has_range) {
        uint32_t range_position = best_equality_columns;

        if (range_position >= best_index->key->num_columns) {
            index_scan_selection_free(&candidate);
            return INDEX_SELECTION_ERROR;
        }

        uint32_t column_index = best_index->key->column_index_array[range_position];

        IndexColumnBounds bounds = {0};

        if (find_column_bounds(collection, column_index, &bounds) != COLUMN_BOUNDS_OK) {
            index_scan_selection_free(&candidate);
            return INDEX_SELECTION_ERROR;
        }

        candidate.has_range = true;
        candidate.range_column_index = column_index;

        if (bounds.lower) {
            candidate.has_lower_bound = true;
            candidate.lower_bound = *bounds.lower;
        }

        if (bounds.upper) {
            candidate.has_upper_bound = true;
            candidate.upper_bound = *bounds.upper;
        }

        candidate.is_not_null_range = bounds.is_not_null;
    }

    candidate.is_exact = 
        !candidate.has_range && candidate.num_equality_terms == best_index->key->num_columns;

    // Transfer the completed selection to the caller
    *selection = candidate;

    return INDEX_SELECTION_FOUND;
}


/* ---------- QueryPlan Creation utilities ---------- */

bool build_plan_select(QueryPlan *plan, PlanNodeCreationContext *context) {
    if (!plan || plan->root || plan->amount_plan_nodes != 0) {
        return false;
    }

    if (!context || 
        !context->root || context->root->type != AST_SELECT || 
        !context->bound_output || context->bound_output->type != BOUND_STATEMENT_SELECT) {
        return false;
    }

    // TODO Implementation


    return true;
}

bool build_plan_insert(QueryPlan *plan, PlanNodeCreationContext *context) {
    if (!plan || plan->root || plan->amount_plan_nodes != 0) {
        return false;
    }

    if (!context || 
        !context->root || context->root->type != AST_INSERT || 
        !context->bound_output || context->bound_output->type != BOUND_STATEMENT_INSERT) {
        return false;
    }

    PlanNode *node = plan_node_create(PLAN_INSERT, context);

    if (!node) {
        return false;
    }

    if (!query_plan_set_root(plan, node)) {
        plan_node_free(node);
        return false;
    }

    return true;
}

bool build_plan_update(QueryPlan *plan, PlanNodeCreationContext *context) {
    if (!plan || plan->root || plan->amount_plan_nodes != 0) {
        return false;
    }

    if (!context || 
        !context->root || context->root->type != AST_UPDATE || 
        !context->bound_output || context->bound_output->type != BOUND_STATEMENT_UPDATE) {
        return false;
    }

    // Validate bound UPDATE metadata
    const BoundUpdateValues *update = &context->bound_output->data.update;

    if (!update || !update->table || !update->values || update->num_values == 0) {
        return false;
    }

    // Check for potential WHERE expression
    WhereNode *where = context->root->node_contents.update.where;

    if (where && !where->expression) {
        return false;
    }

    ExpressionNode *predicate = where ? where->expression : NULL;

    // An UPDATE node is the plan's root 
    PlanNode *update_node = plan_node_create(PLAN_UPDATE, context);

    if (!update_node) {
        return false;
    }

    if (!query_plan_set_root(plan, update_node)) {
        plan_node_free(update_node);
        return false;
    }

    // Build the FILTER and appropriate scan subtree
    if (!build_plan_scan(plan, update_node, update->table, predicate, context)) {
        plan_node_free(plan->root);

        plan->root = NULL;
        plan->amount_plan_nodes = 0;
        return false;
    }

    return true;
}

bool build_plan_delete(QueryPlan *plan, PlanNodeCreationContext *context) {
    if (!plan || plan->root || plan->amount_plan_nodes != 0) {
        return false;
    }

    if (!context || 
        !context->root || context->root->type != AST_DELETE || 
        !context->bound_output || context->bound_output->type != BOUND_STATEMENT_DELETE) {
        return false;
    }

    // Validate bound DELETE metadata
    const BoundDeleteValues *delete = &context->bound_output->data.delete;

    if (!delete || !delete->table ||
        (delete->where && !delete->where->expression)) {
        return false;
    }

    ExpressionNode *predicate = delete->where ? delete->where->expression : NULL;

    // A DELETE node is the plan's root 
    PlanNode *delete_node = plan_node_create(PLAN_DELETE, context);

    if (!delete_node) {
        return false;
    }

    if (!query_plan_set_root(plan, delete_node)) {
        plan_node_free(delete_node);
        return false;
    }

    // Build the FILTER and appropriate scan subtree
    if (!build_plan_scan(plan, delete_node, delete->table, predicate, context)) {
        plan_node_free(plan->root);

        plan->root = NULL;
        plan->amount_plan_nodes = 0;

        return false;
    }

    return true;
}

bool build_plan_ddl(QueryPlan *plan, PlanNodeCreationContext *context) {
    if (!plan || plan->root || plan->amount_plan_nodes != 0) {
        return false;
    }

    if (!context || !context->root || !context->bound_output) {
        return false;
    }

    PlanNode *node = NULL;

    switch (context->root->type) {
        case AST_CREATE_TABLE:
            if (context->bound_output->type != BOUND_STATEMENT_CREATE_TABLE) {
                return false;
            }

            node = plan_node_create(PLAN_CREATE_TABLE, context);
            break;

        case AST_DROP_TABLE:
            if (context->bound_output->type != BOUND_STATEMENT_DROP_TABLE) {
                return false;
            }

            node = plan_node_create(PLAN_DROP_TABLE, context);
            break;
        
        case AST_ALTER_TABLE:
            if (context->bound_output->type != BOUND_STATEMENT_ALTER_TABLE) {
                return false;
            }

            node = plan_node_create(PLAN_ALTER_TABLE, context);
            break;

        case AST_TRUNCATE_TABLE:
            if (context->bound_output->type != BOUND_STATEMENT_TRUNCATE_TABLE) {
                return false;
            }

            node = plan_node_create(PLAN_TRUNCATE_TABLE, context);
            break;

        case AST_CREATE_INDEX:
            if (context->bound_output->type != BOUND_STATEMENT_CREATE_INDEX) {
                return false;
            }

            node = plan_node_create(PLAN_CREATE_INDEX, context);
            break;

        case AST_DROP_INDEX:
            if (context->bound_output->type != BOUND_STATEMENT_DROP_INDEX) {
                return false;
            }

            node = plan_node_create(PLAN_DROP_INDEX, context);
            break;

        default:
            return false;
    }

    if (!query_plan_set_root(plan, node)) {
        plan_node_free(node);
        return false;
    }

    return true;
}

bool build_plan_scan(QueryPlan *plan, PlanNode *parent, Table *table, ExpressionNode *predicate,
    PlanNodeCreationContext *context) {
    if (!plan || !plan->root || !parent || !table || !context) {
        return false;
    }

    if (!plan_node_belongs_in_plan(plan->root, parent) || parent->left) {
        return false;
    }

    PlanNode *scan_parent = parent;

    // WHERE predicate exists -> Create and attach the FILTER node
    if (predicate) {
        PlanNodeCreationContext filter_context = *context;

        filter_context.operation.filter.predicate = predicate;
        filter_context.operation.filter.columns = NULL;
        filter_context.operation.filter.num_columns = 0;

        PlanNode *filter = plan_node_create(PLAN_FILTER, &filter_context);

        if (!filter) {
            return false;
        }

        if (!plan_node_attach_left(plan, parent, filter)) {
            plan_node_free(filter);
            return false;
        }

        // The scan will become the FILTER's child
        scan_parent = filter;
    }

    // Choose the best scan access plan (Sequential / Index)
    PlanNode *scan = choose_access_path(table, predicate, context);

    if (!scan) {
        return false;
    }

    if (!plan_node_attach_left(plan, scan_parent, scan)) {
        plan_node_free(scan);
        return false;
    }

    return true;
}

/* ---------- QueryPlan Creation utilities ---------- */

// Finds an index compatible with an ordered set of columns
Index *find_index_for_columns(const Table *table, const uint32_t *column_ids, uint32_t num_columns,
    bool *is_exact) {
    if (!table || !table->table_schema || !table->is_materialized || 
        !table->primary_index || 
        (table->total_secondary_indexes > 0 && !table->secondary_indexes)) {
        return NULL;
    }

    if (!column_ids || num_columns == 0) {
        return NULL;
    }

    // Check all indexes for exact key match
    if (index_key_matches_key(table->primary_index, column_ids, num_columns)) {
        return table->primary_index;
    }

    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        Index *index = table->secondary_indexes[i];

        if (!index) {
            return NULL;
        }

        if (index_key_matches_key(table->secondary_indexes[i], column_ids, num_columns)) {
            return table->secondary_indexes[i];
        }
    }

    // Check all indexes for prefix key match
    if (index_key_matches_prefix(table->primary_index, column_ids, num_columns)) {
        return table->primary_index;
    }

    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        Index *index = table->secondary_indexes[i];

        if (!index) {
            return NULL;
        }

        if (index_key_matches_prefix(table->secondary_indexes[i], column_ids, num_columns)) {
            return table->secondary_indexes[i];
        }
    }

    return NULL;
}

// Analyzes an expression and constructs an access-path PlanNode
PlanNode *choose_access_path(Table *table, ExpressionNode *predicate, PlanNodeCreationContext *context) {
    if (!table || !context) {
        return NULL;
    }

    PlanNodeCreationContext scan_context = *context;

    // No WHERE predicate -> Perform a sequential scan
    if (!predicate) {
        scan_context.operation.seq_scan.relation_index = 0;

        return plan_node_create(PLAN_SEQ_SCAN, &scan_context);
    }

    IndexPredicateCollection collection = {0};
    IndexScanSelection selection = {0};

    // Collect all indexable predicates from the WHERE expression
    if (!collect_indexable_predicates(table, predicate, &collection)) {

        index_predicate_collection_free(&collection);
        return NULL;
    }

    // Identify the preferred index for scanning
    IndexSelectionStatus status = select_matching_index(table, &collection, &selection);

    // The selection owns independent term metadata
    index_predicate_collection_free(&collection);

    PlanNode *scan_node = NULL;

    switch (status) {
        case INDEX_SELECTION_FOUND:
            scan_context.operation.index_scan.relation_index = 0;
            scan_context.operation.index_scan.selection = &selection;

            scan_node = plan_node_create(PLAN_INDEX_SCAN, &scan_context);
            break;

        case INDEX_SELECTION_NO_INDEX:
        case INDEX_SELECTION_EMPTY:
            scan_context.operation.seq_scan.relation_index = 0;

            scan_node = plan_node_create(PLAN_SEQ_SCAN, &scan_context);
            break;

        case INDEX_SELECTION_ERROR:
        default:
            break;
    }

    // The scan node now owns its independent metadata copy
    index_scan_selection_free(&selection);

    return scan_node;
}


/* ---------- PlanNode Creation & Validation utilities ---------- */

// Create PlanNode struct and initialize common values
PlanNode *plan_node_create(PlanNodeType type, const PlanNodeCreationContext *context) {
    if (type < PLAN_CREATE_TABLE || type > PLAN_OFFSET) {
        return NULL;
    }

    if (!context || !context->bound_output || !context->root) {
        return NULL;
    }

    if (!plan_context_matches_statement(context)) {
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

    bool success = false;

    switch (node->type) {
        case PLAN_CREATE_TABLE:
            if (context->bound_output->type != BOUND_STATEMENT_CREATE_TABLE) {
                success = false;
                break;
            }

            success = plan_node_init_create_table(node, &context->bound_output->data.create_table);
            break;

        case PLAN_DROP_TABLE:
            if (context->bound_output->type != BOUND_STATEMENT_DROP_TABLE) {
                success = false;
                break;
            }

            success = plan_node_init_drop_table(node, &context->bound_output->data.drop_table);
            break;

        case PLAN_TRUNCATE_TABLE:
            if (context->bound_output->type != BOUND_STATEMENT_TRUNCATE_TABLE) {
                success = false;
                break;
            }

            success = plan_node_init_truncate_table(node, &context->bound_output->data.truncate_table);
            break;

        case PLAN_ALTER_TABLE:
            if (context->bound_output->type != BOUND_STATEMENT_ALTER_TABLE) {
                success = false;
                break;
            }

            success = plan_node_init_alter_table(node, &context->bound_output->data.alter_table);
            break;

        case PLAN_CREATE_INDEX:
            if (context->bound_output->type != BOUND_STATEMENT_CREATE_INDEX) {
                success = false;
                break;
            }

            success = plan_node_init_create_index(node, &context->bound_output->data.create_index);
            break;

        case PLAN_DROP_INDEX:
            if (context->bound_output->type != BOUND_STATEMENT_DROP_INDEX) {
                success = false;
                break;
            }

            success = plan_node_init_drop_index(node, &context->bound_output->data.drop_index);
            break;

        case PLAN_SEQ_SCAN: {
            Table *table = NULL;
            uint32_t relation_index = context->operation.seq_scan.relation_index;

            switch (context->bound_output->type) {
                case BOUND_STATEMENT_SELECT: {
                    const BoundProjection *projection = &context->bound_output->data.projection;

                    if (!projection->relations || relation_index >= projection->num_relations) {
                        success = false;
                        break;
                    }

                    table = projection->relations[relation_index].table;
                    break;
                }

                case BOUND_STATEMENT_UPDATE:
                    if (relation_index != 0) {
                        break;
                    }

                    table = context->bound_output->data.update.table;
                    break;

                case BOUND_STATEMENT_DELETE:
                    if (relation_index != 0) {
                        break;
                    }

                    table = context->bound_output->data.delete.table;
                    break;

                default:
                    break;
            }

            success = plan_node_init_seq_scan(node, table, relation_index);
            break;
        }

        case PLAN_INDEX_SCAN: {
            Table *table = NULL;

            uint32_t relation_index = context->operation.index_scan.relation_index;

            switch (context->bound_output->type) {
                case BOUND_STATEMENT_SELECT: {
                    const BoundProjection *projection = &context->bound_output->data.projection;

                    if (!projection->relations || relation_index >= projection->num_relations) {
                        break;
                    }

                    table = projection->relations[relation_index].table;
                    break;
                }

                case BOUND_STATEMENT_UPDATE:
                    if (relation_index != 0) {
                        break;
                    }

                    table = context->bound_output->data.update.table;
                    break;

                case BOUND_STATEMENT_DELETE:
                    if (relation_index != 0) {
                        break;
                    }

                    table = context->bound_output->data.delete.table;
                    break;

                default:
                    break;
            }

            success = plan_node_init_index_scan(
                node,
                table,
                context->operation.index_scan.selection,
                relation_index
            );
            break;
        }

        case PLAN_FILTER:
            if (context->bound_output->type != BOUND_STATEMENT_SELECT &&
                context->bound_output->type != BOUND_STATEMENT_UPDATE &&
                context->bound_output->type != BOUND_STATEMENT_DELETE) {
                success = false;
                break;
            }

            if (context->bound_output->type == BOUND_STATEMENT_SELECT) {
                const BoundProjection *projection = &context->bound_output->data.projection;

                if (!plan_filter_columns_match_projection(
                        projection,
                        context->operation.filter.columns,
                        context->operation.filter.num_columns)) {
                    success = false;
                    break;
                }
            }
            else {
                Table *table = NULL;

                if (context->bound_output->type == BOUND_STATEMENT_UPDATE) {
                    table = context->bound_output->data.update.table;
                }
                else {
                    table = context->bound_output->data.delete.table;
                }

                if (!plan_filter_columns_match_table(
                        table, 
                        context->operation.filter.columns, 
                        context->operation.filter.num_columns)) {
                    success = false;
                    break;
                }   
            }

            success = plan_node_init_filter(
                node,
                context->operation.filter.predicate,
                context->operation.filter.columns,
                context->operation.filter.num_columns
            );

            break;

        case PLAN_PROJECT:
            if (context->bound_output->type != BOUND_STATEMENT_SELECT) {
                success = false;
                break;
            }

            success = plan_node_init_projection(node, &context->bound_output->data.projection);
            break;

        case PLAN_JOIN:
            if (context->bound_output->type != BOUND_STATEMENT_SELECT ||
                context->root->type != AST_SELECT) {
                success = false;
                break;
            }

            success = plan_node_init_join(node, context->operation.join.join);
            break;

        case PLAN_INSERT:
            if (context->bound_output->type != BOUND_STATEMENT_INSERT) {
                success = false;
                break;
            }

            success = plan_node_init_insert(node, &context->bound_output->data.insertion);
            break;

        case PLAN_UPDATE:
            if (context->bound_output->type != BOUND_STATEMENT_UPDATE) {
                success = false;
                break;
            }

            success = plan_node_init_update(node, &context->bound_output->data.update);
            break;

        case PLAN_DELETE:
            if (context->bound_output->type != BOUND_STATEMENT_DELETE) {
                success = false;
                break;
            }

            success = plan_node_init_delete(node, &context->bound_output->data.delete);
            break;

        case PLAN_AGGREGATE:
            if (context->bound_output->type != BOUND_STATEMENT_SELECT ||
                context->root->type != AST_SELECT) {
                success = false;
                break;
            }

            success = plan_node_init_aggregate(
                node,
                context->operation.aggregate.group_expressions,
                context->operation.aggregate.num_group_expressions,
                context->operation.aggregate.aggregate_expressions,
                context->operation.aggregate.num_aggregate_expressions
            );
            break;

        case PLAN_ORDER_BY:
            if (context->bound_output->type != BOUND_STATEMENT_SELECT ||
                context->root->type != AST_SELECT) {
                success = false;
                break;
            }

            success = plan_node_init_order_by(node, context->operation.order_by.order_by);
            break;

        case PLAN_LIMIT:
            if (context->bound_output->type != BOUND_STATEMENT_SELECT ||
                context->root->type != AST_SELECT) {
                success = false;
                break;
            }

            success = plan_node_init_limit(node, context->root->node_contents.select.limit);
            break;

        case PLAN_OFFSET:
            if (context->bound_output->type != BOUND_STATEMENT_SELECT ||
                context->root->type != AST_SELECT) {
                success = false;
                break;
            }

            success = plan_node_init_offset(node, context->root->node_contents.select.offset);
            break;


        default:
            success = false;
            break;
            
    }

    if (!success) {
        plan_node_free(node);
        return NULL;
    }

    return node;
}

// Validate that the semantic output type matches the AST root type
bool plan_context_matches_statement(const PlanNodeCreationContext *context) {
    if (!context || !context->root || !context->bound_output) {
        return false;
    }

    switch (context->bound_output->type) {
        case BOUND_STATEMENT_SELECT:
            return context->root->type == AST_SELECT;

        case BOUND_STATEMENT_INSERT:
            return context->root->type == AST_INSERT;

        case BOUND_STATEMENT_UPDATE:
            return context->root->type == AST_UPDATE;

        case BOUND_STATEMENT_DELETE:
            return context->root->type == AST_DELETE;

        case BOUND_STATEMENT_CREATE_TABLE:
            return context->root->type == AST_CREATE_TABLE;

        case BOUND_STATEMENT_DROP_TABLE:
            return context->root->type == AST_DROP_TABLE;

        case BOUND_STATEMENT_TRUNCATE_TABLE:
            return context->root->type == AST_TRUNCATE_TABLE;

        case BOUND_STATEMENT_ALTER_TABLE:
            return context->root->type == AST_ALTER_TABLE;

        case BOUND_STATEMENT_CREATE_INDEX:
            return context->root->type == AST_CREATE_INDEX;

        case BOUND_STATEMENT_DROP_INDEX:
            return context->root->type == AST_DROP_INDEX;

        default:
            return false;
    }
}

// Filter-specific validation of projected columns in SELECT
bool plan_filter_columns_match_projection(const BoundProjection *projection,
    const ProjectionColumn *columns, uint32_t num_columns) {
    if (!projection || (num_columns > 0 && !columns)) {
        return false;
    }

    for (uint32_t i = 0; i < num_columns; i++) {
        uint32_t relation_index = columns[i].relation_index;

        if (!projection->relations || relation_index >= projection->num_relations) {
            return false;
        }

        if (!columns[i].table || projection->relations[relation_index].table != columns[i].table) {
            return false;
        }
    }

    return true;
}

// Filter-specific validation of columns in UPDATE/DELETE
bool plan_filter_columns_match_table(const Table *table, const ProjectionColumn *columns,
    uint32_t num_columns) {
    if (!table || (num_columns > 0 && !columns)) {
        return false;
    }

    for (uint32_t i = 0; i < num_columns; i++) {
        if (columns[i].table != table || columns[i].relation_index != 0) {
            return false;
        }
    }

    return true;
}


/* ---------- PlanNode Operation-specific Initializers ---------- */

// Type-specific PlanNode initialization helpers
bool plan_node_init_projection(PlanNode *node, const BoundProjection *bound_projection) {
    if (!node || node->type != PLAN_PROJECT || !bound_projection) {
        return false;
    }

    node->operation.plan_project.projection = bound_projection;
    return true;
}

bool plan_node_init_insert(PlanNode *node, const BoundInsertionValues *bound_insertion_values) {
    if (!node || node->type != PLAN_INSERT ||
        !bound_insertion_values || !bound_insertion_values->table ||
        (bound_insertion_values->num_values > 0 && !bound_insertion_values->values)) {
        return false;
    }

    node->operation.plan_insert.table = bound_insertion_values->table;
    node->operation.plan_insert.values = bound_insertion_values->values;
    node->operation.plan_insert.num_values = bound_insertion_values->num_values;

    return true;
}

bool plan_node_init_update(PlanNode *node, const BoundUpdateValues *bound_update_values) {
    if (!node || node->type != PLAN_UPDATE ||
        !bound_update_values || !bound_update_values->table ||
        !bound_update_values->values || bound_update_values->num_values == 0) {
        return false;
    }

    node->operation.plan_update.table = bound_update_values->table;
    node->operation.plan_update.values = bound_update_values->values;
    node->operation.plan_update.num_values = bound_update_values->num_values;
    return true;
}

bool plan_node_init_delete(PlanNode *node, const BoundDeleteValues *bound_delete_values) {
    if (!node || node->type != PLAN_DELETE ||
        !bound_delete_values || !bound_delete_values->table) {
        return false;
    }

    node->operation.plan_delete.table = bound_delete_values->table;
    return true;
}

bool plan_node_init_create_table(PlanNode *node, const BoundCreateTable *bound_create_table) {
    if (!node || node->type != PLAN_CREATE_TABLE || 
        !bound_create_table || !bound_create_table->create_table) {
        return false;
    }

    node->operation.plan_create_table.definition = bound_create_table->create_table;
    return true;
}

bool plan_node_init_drop_table(PlanNode *node, const BoundDropTable *bound_drop_table) {
    if (!node || node->type != PLAN_DROP_TABLE || !bound_drop_table || 
        !bound_drop_table->drop_table || !bound_drop_table->table) {
        return false;
    }

    node->operation.plan_drop_table.table = bound_drop_table->table;
    return true;
}

bool plan_node_init_truncate_table(PlanNode *node, const BoundTruncateTable *bound_truncate_table) {
    if (!node || node->type != PLAN_TRUNCATE_TABLE || !bound_truncate_table ||
        !bound_truncate_table->table || !bound_truncate_table->truncate_table) {
        return false;
    }

    node->operation.plan_truncate_table.table = bound_truncate_table->table;
    return true;
}

bool plan_node_init_alter_table(PlanNode *node, const BoundAlterTable *bound_alter_table) {
    if (!node || node->type != PLAN_ALTER_TABLE || !bound_alter_table || 
        !bound_alter_table->alter_table || !bound_alter_table->result_schema ||
        !bound_alter_table->table) {
        return false;
    }

    node->operation.plan_alter_table.definition = bound_alter_table->alter_table;
    node->operation.plan_alter_table.result_schema = bound_alter_table->result_schema;
    node->operation.plan_alter_table.table = bound_alter_table->table;
    return true;
}

bool plan_node_init_create_index(PlanNode *node, const BoundCreateIndex *bound_create_index) {
    if (!node || node->type != PLAN_CREATE_INDEX ||
        !bound_create_index || !bound_create_index->table || !bound_create_index->create_index ||
        !bound_create_index->column_indexes || bound_create_index->num_columns == 0 ||
        bound_create_index->create_index->index_name[0] == '\0') {
        return false;
    }

    if ((size_t)bound_create_index->num_columns > SIZE_MAX / sizeof(uint32_t)) {
        return false;
    }

    node->operation.plan_create_index.column_indexes = 
        (uint32_t *) malloc((size_t)bound_create_index->num_columns * sizeof(uint32_t));

    if (!node->operation.plan_create_index.column_indexes) {
        return false;
    }

    memcpy(
        node->operation.plan_create_index.column_indexes,
        bound_create_index->column_indexes,
        (size_t)bound_create_index->num_columns * sizeof(uint32_t)
    );

    node->operation.plan_create_index.table = bound_create_index->table;
    
    memcpy(
        node->operation.plan_create_index.index_name,
        bound_create_index->create_index->index_name,
        sizeof(node->operation.plan_create_index.index_name)
    );

    node->operation.plan_create_index.num_columns = bound_create_index->num_columns;

    return true;
}

bool plan_node_init_drop_index(PlanNode *node, const BoundDropIndex *bound_drop_index) {
    if (!node || node->type != PLAN_DROP_INDEX || !bound_drop_index || 
        !bound_drop_index->drop_index || !bound_drop_index->index ||
        !bound_drop_index->table) {
        return false;
    }

    node->operation.plan_drop_index.index = bound_drop_index->index;
    node->operation.plan_drop_index.table = bound_drop_index->table;
    return true;
}

bool plan_node_init_seq_scan(PlanNode *node, Table *table, uint32_t relation_index) {
    if (!node || node->type != PLAN_SEQ_SCAN || !table) {
        return false;
    }

    node->operation.plan_seq_scan.table = table;
    node->operation.plan_seq_scan.relation_index = relation_index;
    return true;
}

bool plan_node_init_index_scan(PlanNode *node, Table *table, const IndexScanSelection *selection,
    uint32_t relation_index) {
    if (!node || node->type != PLAN_INDEX_SCAN ||
        !table || !selection || !selection->index) {
        return false;
    }

    Index *index = selection->index;

    // Validate index metadata
    if (!index->key || !index->key->column_index_array || index->key->num_columns == 0) {
        return false;
    }

    // Ensure the selected index belongs to the table
    if (table_find_index(table, index->name) != index) {
        return false;
    }

    uint32_t num_equality_terms = selection->num_equality_terms;

    // Validate equality-prefix metadata
    if (num_equality_terms > index->key->num_columns ||
        (num_equality_terms > 0 && !selection->equality_terms)) {
        return false;
    }

    // An index scan must contain at least one usable equality or range condition
    if (num_equality_terms == 0 && !selection->has_range) {
        return false;
    }

    // Validate each equality term
    for (uint32_t i = 0; i < num_equality_terms; i++) {
        const IndexPredicateTerm *term = &selection->equality_terms[i];

        // Terms must follow index-key order.
        if (term->column_index != index->key->column_index_array[i]) {
            return false;
        }

        switch (term->type) {
            case INDEX_PRED_EQ:
                if (!is_non_null_literal(term->value)) {
                    return false;
                }
                break;

            case INDEX_PRED_IS_NULL:
                if (term->value != NULL) {
                    return false;
                }
                break;

            default:
                return false;
        }
    }

    // Validate range metadata
    if (selection->has_range) {
        // The range must follow the equality prefix
        if (num_equality_terms >= index->key->num_columns) {
            return false;
        }

        uint32_t expected_range_column = index->key->column_index_array[num_equality_terms];

        if (selection->range_column_index != expected_range_column) {
            return false;
        }

        // At least one range condition must exist
        if (!selection->has_lower_bound && !selection->has_upper_bound && !selection->is_not_null_range) {
            return false;
        }

        // Validate lower boundary
        if (selection->has_lower_bound) {
            const IndexPredicateTerm *lower = &selection->lower_bound;

            if (lower->column_index != expected_range_column ||
                (lower->type != INDEX_PRED_GT && lower->type != INDEX_PRED_GTE) ||
                !is_non_null_literal(lower->value)) {
                return false;
            }
        }

        // Validate upper boundary
        if (selection->has_upper_bound) {
            const IndexPredicateTerm *upper = &selection->upper_bound;

            if (upper->column_index != expected_range_column ||
                (upper->type != INDEX_PRED_LT && upper->type != INDEX_PRED_LTE) ||
                !is_non_null_literal(upper->value)) {
                return false;
            }
        }
    }
    else {
        // Range-specific fields must not be active
        if (selection->has_lower_bound || selection->has_upper_bound || selection->is_not_null_range) {
            return false;
        }
    }

    // Validate exact-key indicator
    bool expected_exact = !selection->has_range && num_equality_terms == index->key->num_columns;

    if (selection->is_exact != expected_exact) {
        return false;
    }

    // Create an independent copy of the metadata
    IndexScanSelection copied_selection = *selection;

    copied_selection.equality_terms = NULL;

    if (num_equality_terms > 0) {
        if ((size_t)num_equality_terms > SIZE_MAX / sizeof(IndexPredicateTerm)) {
            return false;
        }

        copied_selection.equality_terms = 
            (IndexPredicateTerm *) malloc((size_t)num_equality_terms * sizeof(IndexPredicateTerm));

        if (!copied_selection.equality_terms) {
            return false;
        }

        memcpy(
            copied_selection.equality_terms,
            selection->equality_terms,
            (size_t)num_equality_terms * sizeof(IndexPredicateTerm)
        );
    }

    // Initialize the actual plan node
    node->operation.plan_index_scan.table = table;
    node->operation.plan_index_scan.relation_index = relation_index;
    node->operation.plan_index_scan.selection = copied_selection;

    return true;
}

bool plan_node_init_join(PlanNode *node, const JoinNode *join) {
    if (!node || node->type != PLAN_JOIN || !join) {
        return false;
    }

    PlanJoinType join_type;

    switch (join->join_type) {
        case AST_JOIN_INNER:
            join_type = PLAN_JOIN_INNER;
            break;

        case AST_JOIN_LEFT:
            join_type = PLAN_JOIN_LEFT;
            break;

        case AST_JOIN_RIGHT:
            join_type = PLAN_JOIN_RIGHT;
            break;

        case AST_JOIN_OUTER:
            join_type = PLAN_JOIN_OUTER;
            break;

        default:
            return false;
    }

    // The current plan representation requires a JOIN condition
    if (!join->on || !join->on->expression) {
        return false;
    }

    node->operation.plan_join.join_type = join_type;
    node->operation.plan_join.condition = join->on->expression;

    return true;
}

bool plan_node_init_filter(PlanNode *node, ExpressionNode *expression, const ProjectionColumn *columns,
    uint32_t num_columns) {
    if (!node || node->type != PLAN_FILTER || !expression ||
        (num_columns > 0 && !columns)) {
        return false;
    }

    if (num_columns > 0) {
        if ((size_t)num_columns > SIZE_MAX / sizeof(ProjectionColumn)) {
            return false;
        }

        for (uint32_t i = 0; i < num_columns; i++) {
            if (!columns[i].table) {
                return false;
            }
        }

        node->operation.plan_filter.columns = 
            (ProjectionColumn *) malloc((size_t)num_columns * sizeof(ProjectionColumn));

        if (!node->operation.plan_filter.columns) {
            return false;
        }

        memcpy(
            node->operation.plan_filter.columns,
            columns,
            (size_t)num_columns * sizeof(ProjectionColumn)
        );
    }

    node->operation.plan_filter.expression = expression;
    node->operation.plan_filter.amount_columns = num_columns;

    return true;
}

bool plan_node_init_aggregate(PlanNode *node, ExpressionNode *const *group_expressions,
    uint32_t num_group_expressions, ExpressionNode *const *aggregate_expressions,
    uint32_t num_aggregate_expressions) {
    if (!node || node->type != PLAN_AGGREGATE ||
        (num_group_expressions > 0 && !group_expressions) ||
        (num_aggregate_expressions > 0 && !aggregate_expressions) ||
        (num_group_expressions == 0 && num_aggregate_expressions == 0)) {
        return false;
    }

    if (num_group_expressions > 0) {
        if ((size_t)num_group_expressions > SIZE_MAX / sizeof(ExpressionNode *)) {
            return false;
        }

        for (uint32_t i = 0; i < num_group_expressions; i++) {
            if (!group_expressions[i]) {
                return false;
            }
        }

        node->operation.plan_aggregate.group_expressions = 
            (ExpressionNode **) malloc((size_t)num_group_expressions * sizeof(ExpressionNode *));

        if (!node->operation.plan_aggregate.group_expressions) {
            return false;
        }

        memcpy(
            node->operation.plan_aggregate.group_expressions,
            group_expressions,
            (size_t)num_group_expressions * sizeof(ExpressionNode *)
        );
    }

    if (num_aggregate_expressions > 0) {
        if ((size_t)num_aggregate_expressions > SIZE_MAX / sizeof(ExpressionNode *)) {
            return false;
        }

        for (uint32_t i = 0; i < num_aggregate_expressions; i++) {
            if (!aggregate_expressions[i]) {
                return false;
            }
        }

        node->operation.plan_aggregate.aggregate_expressions = 
            (ExpressionNode **) malloc(
                (size_t)num_aggregate_expressions * sizeof(ExpressionNode *)
            );

        if (!node->operation.plan_aggregate.aggregate_expressions) {
            return false;
        }

        memcpy(
            node->operation.plan_aggregate.aggregate_expressions,
            aggregate_expressions,
            (size_t)num_aggregate_expressions * sizeof(ExpressionNode *)
        );
    }

    node->operation.plan_aggregate.num_group_expressions = num_group_expressions;
    node->operation.plan_aggregate.num_aggregate_expressions = num_aggregate_expressions;

    return true;
}

bool plan_node_init_order_by(PlanNode *node, const OrderByNode *order_by) {
    if (!node || node->type != PLAN_ORDER_BY ||
        !order_by || !order_by->column_refs ||
        !order_by->types ||
        order_by->num_column_refs == 0) {
        return false;
    }

    uint32_t count = order_by->num_column_refs;

    if ((size_t)count > SIZE_MAX / sizeof(ExpressionNode *) ||
        (size_t)count > SIZE_MAX / sizeof(PlanOrderByType)) {
        return false;
    }

    for (uint32_t i = 0; i < count; i++) {
        if (!order_by->column_refs[i] ||
            (order_by->types[i] != AST_ORDER_BY_ASC &&
             order_by->types[i] != AST_ORDER_BY_DESC)) {
            return false;
        }
    }

    node->operation.plan_order_by.expressions = 
        (ExpressionNode **) malloc((size_t)count * sizeof(ExpressionNode *));

    if (!node->operation.plan_order_by.expressions) {
        return false;
    }

    node->operation.plan_order_by.types = 
        (PlanOrderByType *) malloc((size_t)count * sizeof(PlanOrderByType));

    if (!node->operation.plan_order_by.types) {
        return false;
    }

    memcpy(
        node->operation.plan_order_by.expressions,
        order_by->column_refs,
        (size_t)count * sizeof(ExpressionNode *)
    );

    for (uint32_t i = 0; i < count; i++) {
        node->operation.plan_order_by.types[i] =
            order_by->types[i] == AST_ORDER_BY_ASC
                ? PLAN_ORDER_BY_ASC
                : PLAN_ORDER_BY_DESC;
    }

    node->operation.plan_order_by.num_expressions = count;

    return true;
}

bool plan_node_init_limit(PlanNode *node, const LimitNode *limit) {
    if (!node || node->type != PLAN_LIMIT || !limit) {
        return false;
    }

    node->operation.plan_limit.limit = limit->limit;
    return true;
}

bool plan_node_init_offset(PlanNode *node, const OffsetNode *offset) {
    if (!node || node->type != PLAN_OFFSET || !offset) {
        return false;
    }

    node->operation.plan_offset.offset = offset->offset;
    return true;
}


/* ---------- PlanNode utilities ---------- */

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
    if (plan_node_is_reachable(child, parent)) {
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
    if (plan_node_is_reachable(child, parent)) {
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
bool plan_node_is_reachable(PlanNode *start, PlanNode *end) {
    if (!start || !end) {
        printf("plan_node_is_reachable: Invalid inputs or existing connection between them.\n");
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
        has_cycle_left = plan_node_is_reachable(start->left, end);
    }

    if (start->right) {
        has_cycle_right = plan_node_is_reachable(start->right, end);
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
            index_scan_selection_free(&node->operation.plan_index_scan.selection);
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