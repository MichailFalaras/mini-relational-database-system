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


    return true;
}

bool build_ddl_plan(QueryPlan *plan, PlanNodeCreationContext *context) {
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
            if (context->bound_output->type != BOUND_STATEMENT_SELECT) {
                success = false;
                break;
            }

            const BoundProjection *projection = &context->bound_output->data.projection;

            uint32_t relation_index = context->operation.index_scan.relation_index;

            if (!projection->relations || relation_index >= projection->num_relations) {
                success = false;
                break;
            }

            Table *table = projection->relations[relation_index].table;

            success = plan_node_init_index_scan(
                node,
                table,
                context->operation.index_scan.index,
                context->operation.index_scan.key_values,
                context->operation.index_scan.num_key_values,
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

bool plan_node_init_index_scan(PlanNode *node, Table *table, Index *index,
    ExpressionNode *const *key_values, uint32_t num_key_values, uint32_t relation_index) {
    if (!node || node->type != PLAN_INDEX_SCAN ||
        !table || !index || !key_values ||
        num_key_values == 0) {
        return false;
    }

    if (!index->key ||
        !index->key->column_index_array ||
        index->key->num_columns == 0 ||
        num_key_values > index->key->num_columns) {
        return false;
    }

    if (table_find_index(table, index->name) != index) {
        return false;
    }

    if ((size_t)num_key_values > SIZE_MAX / sizeof(ExpressionNode *)) {
        return false;
    }

    for (uint32_t i = 0; i < num_key_values; i++) {
        if (!key_values[i]) {
            return false;
        }
    }

    node->operation.plan_index_scan.key_values = 
        (ExpressionNode **) malloc((size_t)num_key_values * sizeof(ExpressionNode *));

    if (!node->operation.plan_index_scan.key_values) {
        return false;
    }

    memcpy(
        node->operation.plan_index_scan.key_values,
        key_values,
        (size_t)num_key_values * sizeof(ExpressionNode *)
    );

    node->operation.plan_index_scan.table = table;
    node->operation.plan_index_scan.index = index;
    node->operation.plan_index_scan.num_key_values = num_key_values;
    node->operation.plan_index_scan.relation_index = relation_index;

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