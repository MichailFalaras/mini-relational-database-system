#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/semantic_binder.h"
#include "../src/semantic_binder/semantic_binder_utils.h"
#include "../include/expressions.h"
#include "../include/table.h"
#include "../include/database.h"
#include "../include/schema.h"
#include "../include/data_types.h"
#include "../include/ast.h"
#include "../include/tokenizer.h"
#include "../include/parser.h"
#include "../include/constraints.h"
#include "../include/index.h"
#include "../src/data_types/data_types_utils.h"
#include "../include/query_optimizer.h"


#define ASSERT(condition) \
    if (!(condition)) { \
        goto cleanup;  \
    }


/* ---------- Helpers ---------- */

typedef struct ddl_binder_test_fixture {
    Database db;

    Table tables[3];
    Table *table_ptrs[3];

    Schema schemas[3];

    Column employee_columns[4];
    Column department_columns[3];
    Column department_locations_columns[2];

    Column *employee_column_ptrs[4];
    Column *department_column_ptrs[3];
    Column *department_locations_columns_ptrs[2];

    // Existing constraints for FK target validation
    Constraint department_pk;
    Constraint department_unique;
    Constraint *department_constraint_ptrs[2];

    uint32_t department_pk_columns[1];
    uint32_t department_unique_columns[1];

    // Composite PRIMARY KEY for department_locations
    Constraint department_locations_pk;
    Constraint *department_locations_constraint_ptrs[1];
    uint32_t department_locations_pk_columns[2];

    // Existing index for DROP/CREATE INDEX binding
    Index employee_name_index;
    IndexKey employee_name_index_key;
    uint32_t employee_name_index_columns[1];
    Index *employee_secondary_indexes[1];

    // Canonical indexes
    Index canonical_indexes[3];
    IndexKey canonical_index_keys[3];

    uint32_t employee_canonical_columns[1];
    uint32_t department_canonical_columns[1];
    uint32_t department_locations_canonical_columns[2];

    BindingContext context;
} DDLBinderTestFixture;


// Initialize a Column structure
static void init_ddl_test_column(Column *column, const char *name, DataType type, DataTypeArgs args) {
    memset(column, 0, sizeof(*column));

    snprintf(column->name, sizeof(column->name), "%s", name);

    column->type = type;
    column->type_args = args;
    column->serialized_size = get_serialized_value_size(type, args);
}

// Initialize DDL binder fixture
static void init_ddl_binder_fixture(DDLBinderTestFixture *fixture) {
    memset(fixture, 0, sizeof(*fixture));

    // Employees 
    init_ddl_test_column(&fixture->employee_columns[0], "id", INTEGER, (DataTypeArgs){0});
    init_ddl_test_column(&fixture->employee_columns[1], "name", VARCHAR, (DataTypeArgs){.length = 64});
    init_ddl_test_column(&fixture->employee_columns[2], "salary", DOUBLE, (DataTypeArgs){0});
    init_ddl_test_column(&fixture->employee_columns[3], "department_id", INTEGER, (DataTypeArgs){0});

    for (uint32_t i = 0; i < 4; i++) {
        fixture->employee_column_ptrs[i] = &fixture->employee_columns[i];
    }

    fixture->schemas[0].columns = fixture->employee_column_ptrs;
    fixture->schemas[0].num_columns = 4;

    // Departments
    init_ddl_test_column(&fixture->department_columns[0], "id", INTEGER, (DataTypeArgs){0});
    init_ddl_test_column(&fixture->department_columns[1], "name", VARCHAR, (DataTypeArgs){.length = 64});
    init_ddl_test_column(&fixture->department_columns[2], "budget", DOUBLE, (DataTypeArgs){0});

    for (uint32_t i = 0; i < 3; i++) {
        fixture->department_column_ptrs[i] = &fixture->department_columns[i];
    }

    fixture->schemas[1].columns = fixture->department_column_ptrs;
    fixture->schemas[1].num_columns = 3;

    // Department PRIMARY KEY 
    fixture->department_pk.type = PRIMARY_KEY;

    snprintf(
        fixture->department_pk.constraint_name,
        sizeof(fixture->department_pk.constraint_name),
        "%s",
        "pk_departments"
    );

    fixture->department_pk_columns[0] = 0;
    fixture->department_pk.constraint_data.primary_key.amount_columns = 1;
    fixture->department_pk.constraint_data.primary_key.primary_key_columns = fixture->department_pk_columns;

    // Department UNIQUE
    fixture->department_unique.type = UNIQUE;

    snprintf(
        fixture->department_unique.constraint_name,
        sizeof(fixture->department_unique.constraint_name),
        "%s",
        "uq_departments_name"
    );

    fixture->department_unique_columns[0] = 1;
    fixture->department_unique.constraint_data.unique_cols.amount_columns = 1;
    fixture->department_unique.constraint_data.unique_cols.column_refs = fixture->department_unique_columns;

    fixture->department_constraint_ptrs[0] = &fixture->department_pk;
    fixture->department_constraint_ptrs[1] = &fixture->department_unique;

    fixture->schemas[1].constraints = fixture->department_constraint_ptrs;
    fixture->schemas[1].num_constraints = 2;

    // Department Locations
    init_ddl_test_column(&fixture->department_locations_columns[0], "department_id", INTEGER, (DataTypeArgs){0});
    init_ddl_test_column(&fixture->department_locations_columns[1], "location_id", INTEGER, (DataTypeArgs){0});

    for (uint32_t i = 0; i < 2; i++) {
        fixture->department_locations_columns_ptrs[i] = &fixture->department_locations_columns[i];
    }

    fixture->schemas[2].columns = fixture->department_locations_columns_ptrs;
    fixture->schemas[2].num_columns = 2;

    // Department Locations PRIMARY KEY
    fixture->department_locations_pk.type = PRIMARY_KEY;

    snprintf(
        fixture->department_locations_pk.constraint_name,
        sizeof(fixture->department_locations_pk.constraint_name),
        "%s",
        "pk_department_locations"
    );

    // Composite primary key:
    // PRIMARY KEY (department_id, location_id)
    fixture->department_locations_pk_columns[0] = 0;
    fixture->department_locations_pk_columns[1] = 1;

    fixture->department_locations_pk.constraint_data.primary_key.amount_columns = 2;

    fixture->department_locations_pk.constraint_data.primary_key.primary_key_columns =
        fixture->department_locations_pk_columns;

    // Register constraint within the schema
    fixture->department_locations_constraint_ptrs[0] = &fixture->department_locations_pk;
    fixture->schemas[2].constraints = fixture->department_locations_constraint_ptrs;
    fixture->schemas[2].num_constraints = 1;

    // Tables
    snprintf(
        fixture->tables[0].name,
        sizeof(fixture->tables[0].name),
        "%s",
        "employees"
    );

    snprintf(
        fixture->tables[1].name,
        sizeof(fixture->tables[1].name),
        "%s",
        "departments"
    );

    snprintf(
        fixture->tables[2].name,
        sizeof(fixture->tables[2].name),
        "%s",
        "department_locations"
    );

    fixture->tables[0].table_schema = &fixture->schemas[0];
    fixture->tables[1].table_schema = &fixture->schemas[1];
    fixture->tables[2].table_schema = &fixture->schemas[2];

    // Employees canonical index: id
    fixture->employee_canonical_columns[0] = 0;

    fixture->canonical_index_keys[0].num_columns = 1;
    fixture->canonical_index_keys[0].column_index_array = fixture->employee_canonical_columns;

    fixture->canonical_indexes[0].key = &fixture->canonical_index_keys[0];
    fixture->tables[0].primary_index = &fixture->canonical_indexes[0];

    // Departments canonical index: id
    fixture->department_canonical_columns[0] = 0;

    fixture->canonical_index_keys[1].num_columns = 1;
    fixture->canonical_index_keys[1].column_index_array = fixture->department_canonical_columns;

    fixture->canonical_indexes[1].key = &fixture->canonical_index_keys[1];
    fixture->tables[1].primary_index = &fixture->canonical_indexes[1];

    // Department locations canonical index:
    // (department_id, location_id)
    fixture->department_locations_canonical_columns[0] = 0;
    fixture->department_locations_canonical_columns[1] = 1;

    fixture->canonical_index_keys[2].num_columns = 2;
    fixture->canonical_index_keys[2].column_index_array = fixture->department_locations_canonical_columns;
    
    fixture->canonical_indexes[2].key = &fixture->canonical_index_keys[2];
    fixture->tables[2].primary_index = &fixture->canonical_indexes[2];
 
    // Existing Secondary Index
    snprintf(
        fixture->employee_name_index.name,
        sizeof(fixture->employee_name_index.name),
        "%s",
        "idx_employees_name"
    );

    fixture->employee_name_index_columns[0] = 1;
    fixture->employee_name_index_key.num_columns = 1;
    fixture->employee_name_index_key.column_index_array = fixture->employee_name_index_columns;
    fixture->employee_name_index.key = &fixture->employee_name_index_key;
    fixture->employee_name_index.type = SECONDARY_INDEX;

    fixture->employee_secondary_indexes[0] = &fixture->employee_name_index;
    fixture->tables[0].secondary_indexes = fixture->employee_secondary_indexes;
    fixture->tables[0].total_secondary_indexes = 1;

    // Database Registry
    fixture->table_ptrs[0] = &fixture->tables[0];
    fixture->table_ptrs[1] = &fixture->tables[1];
    fixture->table_ptrs[2] = &fixture->tables[2];

    fixture->db.tables = fixture->table_ptrs;
    fixture->db.table_count = 3;

    // Binding Context
    fixture->context.db = &fixture->db;

    fixture->context.relations = NULL;
    fixture->context.num_relations = 0;

    fixture->context.aggregate_depth = 0;
    fixture->context.current_clause = BIND_CLAUSE_SELECT;
}

static void cleanup_ddl_binder_fixture(DDLBinderTestFixture *fixture) {
    if (!fixture) {
        return;
    }

    free(fixture->context.relations);

    fixture->context.relations = NULL;
    fixture->context.num_relations = 0;
}


/* ---------- Parsing Helpers ---------- */

#define ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))

typedef struct test_token {
    const char *value;
    TokenType type;
} TestToken;

// Create a parser from manually specified tokens
static Parser *create_test_parser(const TestToken *tokens, uint32_t count) {
    if (!tokens || count == 0) return NULL;

    TokenArray *token_array = token_array_create();

    if (!token_array) {
        return NULL;
    }

    for (uint32_t i = 0; i < count; i++) {
        size_t length = strlen(tokens[i].value) + 1;
        char *token_str = (char *) malloc(length);
        if (!token_str) {
            token_array_free(token_array);
            return NULL;
        }
        memcpy(token_str, tokens[i].value, length);

        Token *token = token_create(token_str, tokens[i].type);
        if (!token) {
            free(token_str);
            token_array_free(token_array);
            return NULL;
        }
        token_array_push(token_array, token);
    }

    Parser *parser = parser_init(token_array);

    if (!parser) {
        token_array_free(token_array);
    }

    return parser;
}

// Free parser and AST resources
static void free_test_parser(Parser *parser, ASTNode *root) {
    if (root) {
        ast_free_node(root);
    }

    if (parser) {
        parser_free(parser);
    }
}


/* ---------- DDL Query Planner Fixture ---------- */

typedef struct ddl_planner_test_fixture {
    DDLBinderTestFixture binder;
    Parser *parser;
    ASTNode *root;
    BoundStatement bound;
    QueryPlan *plan;
} DDLPlannerTestFixture;

static void init_ddl_planner_fixture(DDLPlannerTestFixture *fixture) {
    memset(fixture, 0, sizeof(*fixture));
    init_ddl_binder_fixture(&fixture->binder);

    // CREATE INDEX requires a materialized table and an index registry.
    for (uint32_t i = 0; i < 3; i++) {
        fixture->binder.tables[i].is_materialized = true;
    }
}

static void cleanup_ddl_planner_fixture(DDLPlannerTestFixture *fixture) {
    if (!fixture) {
        return;
    }

    // PlanNodes may borrow AST/binder/database metadata.
    query_plan_free(fixture->plan);
    bound_statement_free(&fixture->bound);
    cleanup_ddl_binder_fixture(&fixture->binder);
    free_test_parser(fixture->parser, fixture->root);
}

/* ---------- DDL query planner tests ---------- */

int test_plan_create_table_basic() {
    int result = 1;
    
    DDLPlannerTestFixture fixture = {0};

    TestToken tokens[] = {
        {"CREATE TABLE", KEYWORD}, {"projects", IDENTIFIER}, {"(", PUNCTUATION},
        {"id", IDENTIFIER}, {"INTEGER", KEYWORD}, {",", PUNCTUATION},
        {"name", IDENTIFIER}, {"VARCHAR", KEYWORD}, {"(", PUNCTUATION},
        {"64", NUMBER}, {")", PUNCTUATION}, {")", PUNCTUATION},
        {";", PUNCTUATION}
    };

    init_ddl_planner_fixture(&fixture);

    // Parse the token array into an AST
    fixture.parser = create_test_parser(tokens, ARRAY_SIZE(tokens));
    ASSERT(fixture.parser != NULL);

    fixture.root = parse(fixture.parser);
    ASSERT(fixture.root != NULL);
    ASSERT(fixture.root->type == AST_CREATE_TABLE);

    // Bind through the generic semantic binder
    ASSERT(bind_statement(fixture.root, &fixture.binder.db, &fixture.bound));
    ASSERT(fixture.bound.type == BOUND_STATEMENT_CREATE_TABLE);

    // Build the plan through the public planner entry point
    fixture.plan = query_plan_build(fixture.root, &fixture.bound);
    ASSERT(fixture.plan != NULL);
    ASSERT(fixture.plan->root != NULL);

    // A DDL plan consists of exactly one root node
    ASSERT(fixture.plan->amount_plan_nodes == 1);
    ASSERT(fixture.plan->root->type == PLAN_CREATE_TABLE);
    ASSERT(fixture.plan->root->estimated_cost == 0);
    ASSERT(fixture.plan->root->parent == NULL);
    ASSERT(fixture.plan->root->left == NULL);
    ASSERT(fixture.plan->root->right == NULL);
    ASSERT(fixture.bound.data.create_table.create_table == &fixture.root->node_contents.create_table);
    ASSERT(fixture.plan->root->operation.plan_create_table.definition ==
           fixture.bound.data.create_table.create_table);
    ASSERT(fixture.binder.db.table_count == 3);

    result = 0;
cleanup:
    cleanup_ddl_planner_fixture(&fixture);
    return result;
}

int test_plan_drop_table_basic() {
    int result = 1;

    DDLPlannerTestFixture fixture = {0};

    TestToken tokens[] = {
        {"DROP TABLE", KEYWORD}, {"employees", IDENTIFIER}, {";", PUNCTUATION}
    };

    init_ddl_planner_fixture(&fixture);

    // Parse the token array into an AST
    fixture.parser = create_test_parser(tokens, ARRAY_SIZE(tokens));
    ASSERT(fixture.parser != NULL);

    fixture.root = parse(fixture.parser);
    ASSERT(fixture.root != NULL);
    ASSERT(fixture.root->type == AST_DROP_TABLE);

    // Bind through the generic semantic binder
    ASSERT(bind_statement(fixture.root, &fixture.binder.db, &fixture.bound));
    ASSERT(fixture.bound.type == BOUND_STATEMENT_DROP_TABLE);

    // Build the plan through the public planner entry point
    fixture.plan = query_plan_build(fixture.root, &fixture.bound);
    ASSERT(fixture.plan != NULL);
    ASSERT(fixture.plan->root != NULL);

    // A DDL plan consists of exactly one root node
    ASSERT(fixture.plan->amount_plan_nodes == 1);
    ASSERT(fixture.plan->root->type == PLAN_DROP_TABLE);
    ASSERT(fixture.plan->root->estimated_cost == 0);
    ASSERT(fixture.plan->root->parent == NULL);
    ASSERT(fixture.plan->root->left == NULL);
    ASSERT(fixture.plan->root->right == NULL);
    ASSERT(fixture.bound.data.drop_table.table == &fixture.binder.tables[0]);
    ASSERT(fixture.plan->root->operation.plan_drop_table.table == fixture.bound.data.drop_table.table);
    ASSERT(fixture.binder.db.table_count == 3);
    ASSERT(fixture.binder.db.tables[0] == &fixture.binder.tables[0]);

    result = 0;
cleanup:
    cleanup_ddl_planner_fixture(&fixture);
    return result;
}

int test_plan_truncate_table_basic() {
    int result = 1;

    DDLPlannerTestFixture fixture = {0};

    TestToken tokens[] = {
        {"TRUNCATE TABLE", KEYWORD}, {"employees", IDENTIFIER}, {";", PUNCTUATION}
    };

    init_ddl_planner_fixture(&fixture);

    // Parse the token array into an AST
    fixture.parser = create_test_parser(tokens, ARRAY_SIZE(tokens));
    ASSERT(fixture.parser != NULL);

    fixture.root = parse(fixture.parser);
    ASSERT(fixture.root != NULL);
    ASSERT(fixture.root->type == AST_TRUNCATE_TABLE);

    // Bind through the generic semantic binder
    ASSERT(bind_statement(fixture.root, &fixture.binder.db, &fixture.bound));
    ASSERT(fixture.bound.type == BOUND_STATEMENT_TRUNCATE_TABLE);

    // Build the plan through the public planner entry point
    fixture.plan = query_plan_build(fixture.root, &fixture.bound);
    ASSERT(fixture.plan != NULL);
    ASSERT(fixture.plan->root != NULL);

    // A DDL plan consists of exactly one root node
    ASSERT(fixture.plan->amount_plan_nodes == 1);
    ASSERT(fixture.plan->root->type == PLAN_TRUNCATE_TABLE);
    ASSERT(fixture.plan->root->estimated_cost == 0);
    ASSERT(fixture.plan->root->parent == NULL);
    ASSERT(fixture.plan->root->left == NULL);
    ASSERT(fixture.plan->root->right == NULL);
    ASSERT(fixture.bound.data.truncate_table.table == &fixture.binder.tables[0]);
    ASSERT(fixture.plan->root->operation.plan_truncate_table.table ==
           fixture.bound.data.truncate_table.table);
    ASSERT(fixture.binder.db.table_count == 3);
    ASSERT(fixture.binder.tables[0].table_schema == &fixture.binder.schemas[0]);

    result = 0;
cleanup:
    cleanup_ddl_planner_fixture(&fixture);
    return result;
}

int test_plan_alter_table_add_column() {
    int result = 1;

    DDLPlannerTestFixture fixture = {0};

    TestToken tokens[] = {
        {"ALTER TABLE", KEYWORD}, {"employees", IDENTIFIER},
        {"ADD", KEYWORD}, {"COLUMN", KEYWORD}, {"age", IDENTIFIER},
        {"INTEGER", KEYWORD}, {";", PUNCTUATION}
    };

    init_ddl_planner_fixture(&fixture);

    // Parse the token array into an AST
    fixture.parser = create_test_parser(tokens, ARRAY_SIZE(tokens));
    ASSERT(fixture.parser != NULL);

    fixture.root = parse(fixture.parser);
    ASSERT(fixture.root != NULL);
    ASSERT(fixture.root->type == AST_ALTER_TABLE);

    // Bind through the generic semantic binder
    ASSERT(bind_statement(fixture.root, &fixture.binder.db, &fixture.bound));
    ASSERT(fixture.bound.type == BOUND_STATEMENT_ALTER_TABLE);

    // Build the plan through the public planner entry point
    fixture.plan = query_plan_build(fixture.root, &fixture.bound);
    ASSERT(fixture.plan != NULL);
    ASSERT(fixture.plan->root != NULL);

    // A DDL plan consists of exactly one root node
    ASSERT(fixture.plan->amount_plan_nodes == 1);
    ASSERT(fixture.plan->root->type == PLAN_ALTER_TABLE);
    ASSERT(fixture.plan->root->estimated_cost == 0);
    ASSERT(fixture.plan->root->parent == NULL);
    ASSERT(fixture.plan->root->left == NULL);
    ASSERT(fixture.plan->root->right == NULL);
    ASSERT(fixture.bound.data.alter_table.table == &fixture.binder.tables[0]);
    ASSERT(fixture.bound.data.alter_table.result_schema != NULL);
    ASSERT(fixture.plan->root->operation.plan_alter_table.table ==
           fixture.bound.data.alter_table.table);
    ASSERT(fixture.plan->root->operation.plan_alter_table.definition ==
           &fixture.root->node_contents.alter_table);
    ASSERT(fixture.plan->root->operation.plan_alter_table.result_schema ==
           fixture.bound.data.alter_table.result_schema);
    ASSERT(fixture.bound.data.alter_table.result_schema->num_columns == 5);
    ASSERT(fixture.binder.tables[0].table_schema == &fixture.binder.schemas[0]);
    ASSERT(fixture.binder.schemas[0].num_columns == 4);

    result = 0;
cleanup:
    cleanup_ddl_planner_fixture(&fixture);
    return result;
}

int test_plan_create_index_basic() {
    int result = 1;

    DDLPlannerTestFixture fixture = {0};

    TestToken tokens[] = {
        {"CREATE INDEX", KEYWORD}, {"idx_new_basic", IDENTIFIER}, {"ON", KEYWORD},
        {"employees", IDENTIFIER}, {"(", PUNCTUATION},
        {"salary", IDENTIFIER}, {")", PUNCTUATION}, {";", PUNCTUATION}
    };

    init_ddl_planner_fixture(&fixture);

    // Parse the token array into an AST
    fixture.parser = create_test_parser(tokens, ARRAY_SIZE(tokens));
    ASSERT(fixture.parser != NULL);

    fixture.root = parse(fixture.parser);
    ASSERT(fixture.root != NULL);
    ASSERT(fixture.root->type == AST_CREATE_INDEX);

    // Bind through the generic semantic binder
    ASSERT(bind_statement(fixture.root, &fixture.binder.db, &fixture.bound));
    ASSERT(fixture.bound.type == BOUND_STATEMENT_CREATE_INDEX);

    // Build the plan through the public planner entry point
    fixture.plan = query_plan_build(fixture.root, &fixture.bound);
    ASSERT(fixture.plan != NULL);
    ASSERT(fixture.plan->root != NULL);

    // A DDL plan consists of exactly one root node
    ASSERT(fixture.plan->amount_plan_nodes == 1);
    ASSERT(fixture.plan->root->type == PLAN_CREATE_INDEX);
    ASSERT(fixture.plan->root->estimated_cost == 0);
    ASSERT(fixture.plan->root->parent == NULL);
    ASSERT(fixture.plan->root->left == NULL);
    ASSERT(fixture.plan->root->right == NULL);

    CreateIndex *node_index = &fixture.plan->root->operation.plan_create_index;
    BoundCreateIndex *bound_index = &fixture.bound.data.create_index;

    ASSERT(node_index->table == &fixture.binder.tables[0]);
    ASSERT(!strcmp(node_index->index_name, "idx_new_basic"));
    ASSERT(node_index->num_columns == 1);
    ASSERT(bound_index->column_indexes != NULL);
    ASSERT(node_index->column_indexes != NULL);
    ASSERT(node_index->column_indexes != bound_index->column_indexes);
    ASSERT(node_index->column_indexes[0] == bound_index->column_indexes[0]);
    ASSERT(node_index->column_indexes[0] == 2);
    ASSERT(fixture.binder.tables[0].total_secondary_indexes == 1);

    result = 0;
cleanup:
    cleanup_ddl_planner_fixture(&fixture);
    return result;
}

int test_plan_create_index_composite() {
    int result = 1;

    DDLPlannerTestFixture fixture = {0};

    TestToken tokens[] = {
        {"CREATE INDEX", KEYWORD}, {"idx_new_composite", IDENTIFIER}, {"ON", KEYWORD},
        {"employees", IDENTIFIER}, {"(", PUNCTUATION},
        {"department_id", IDENTIFIER}, {",", PUNCTUATION},
        {"salary", IDENTIFIER}, {")", PUNCTUATION}, {";", PUNCTUATION}
    };

    init_ddl_planner_fixture(&fixture);

    // Parse the token array into an AST
    fixture.parser = create_test_parser(tokens, ARRAY_SIZE(tokens));
    ASSERT(fixture.parser != NULL);

    fixture.root = parse(fixture.parser);
    ASSERT(fixture.root != NULL);
    ASSERT(fixture.root->type == AST_CREATE_INDEX);

    // Bind through the generic semantic binder
    ASSERT(bind_statement(fixture.root, &fixture.binder.db, &fixture.bound));
    ASSERT(fixture.bound.type == BOUND_STATEMENT_CREATE_INDEX);

    // Build the plan through the public planner entry point
    fixture.plan = query_plan_build(fixture.root, &fixture.bound);
    ASSERT(fixture.plan != NULL);
    ASSERT(fixture.plan->root != NULL);

    // A DDL plan consists of exactly one root node
    ASSERT(fixture.plan->amount_plan_nodes == 1);
    ASSERT(fixture.plan->root->type == PLAN_CREATE_INDEX);
    ASSERT(fixture.plan->root->estimated_cost == 0);
    ASSERT(fixture.plan->root->parent == NULL);
    ASSERT(fixture.plan->root->left == NULL);
    ASSERT(fixture.plan->root->right == NULL);

    CreateIndex *node_index = &fixture.plan->root->operation.plan_create_index;
    BoundCreateIndex *bound_index = &fixture.bound.data.create_index;

    ASSERT(node_index->table == &fixture.binder.tables[0]);
    ASSERT(!strcmp(node_index->index_name, "idx_new_composite"));
    ASSERT(node_index->num_columns == 2);
    ASSERT(bound_index->num_columns == 2);
    ASSERT(node_index->column_indexes != NULL);
    ASSERT(bound_index->column_indexes != NULL);
    ASSERT(node_index->column_indexes != bound_index->column_indexes);
    ASSERT(node_index->column_indexes[0] == 3);
    ASSERT(node_index->column_indexes[1] == 2);
    ASSERT(node_index->column_indexes[0] == bound_index->column_indexes[0]);
    ASSERT(node_index->column_indexes[1] == bound_index->column_indexes[1]);
    ASSERT(fixture.binder.tables[0].total_secondary_indexes == 1);

    result = 0;
cleanup:
    cleanup_ddl_planner_fixture(&fixture);
    return result;
}

int test_plan_drop_index_basic() {
    int result = 1;

    DDLPlannerTestFixture fixture = {0};

    TestToken tokens[] = {
        {"DROP INDEX", KEYWORD}, {"idx_employees_name", IDENTIFIER},
        {";", PUNCTUATION}
    };

    init_ddl_planner_fixture(&fixture);

    // Parse the token array into an AST
    fixture.parser = create_test_parser(tokens, ARRAY_SIZE(tokens));
    ASSERT(fixture.parser != NULL);

    fixture.root = parse(fixture.parser);
    ASSERT(fixture.root != NULL);
    ASSERT(fixture.root->type == AST_DROP_INDEX);

    // Bind through the generic semantic binder
    ASSERT(bind_statement(fixture.root, &fixture.binder.db, &fixture.bound));
    ASSERT(fixture.bound.type == BOUND_STATEMENT_DROP_INDEX);

    // Build the plan through the public planner entry point
    fixture.plan = query_plan_build(fixture.root, &fixture.bound);
    ASSERT(fixture.plan != NULL);
    ASSERT(fixture.plan->root != NULL);

    // A DDL plan consists of exactly one root node
    ASSERT(fixture.plan->amount_plan_nodes == 1);
    ASSERT(fixture.plan->root->type == PLAN_DROP_INDEX);
    ASSERT(fixture.plan->root->estimated_cost == 0);
    ASSERT(fixture.plan->root->parent == NULL);
    ASSERT(fixture.plan->root->left == NULL);
    ASSERT(fixture.plan->root->right == NULL);
    ASSERT(fixture.bound.data.drop_index.table == &fixture.binder.tables[0]);
    ASSERT(fixture.bound.data.drop_index.index == &fixture.binder.employee_name_index);
    ASSERT(fixture.plan->root->operation.plan_drop_index.table == fixture.bound.data.drop_index.table);
    ASSERT(fixture.plan->root->operation.plan_drop_index.index == fixture.bound.data.drop_index.index);
    ASSERT(fixture.binder.tables[0].secondary_indexes[0] == &fixture.binder.employee_name_index);
    ASSERT(fixture.binder.tables[0].total_secondary_indexes == 1);

    result = 0;
cleanup:
    cleanup_ddl_planner_fixture(&fixture);
    return result;
}

int test_plan_build_invalid_inputs() {
    int result = 1;
    ASTNode root = {0};
    BoundStatement bound = {0};

    root.type = AST_CREATE_TABLE;
    bound.type = BOUND_STATEMENT_CREATE_TABLE;

    // Top-level invalid arguments must be rejected before node creation.
    if (query_plan_build(NULL, &bound) != NULL) return result;
    if (query_plan_build(&root, NULL) != NULL) return result;
    if (query_plan_build(NULL, NULL) != NULL) return result;

    // Uninitialized and mismatched binding results are invalid.
    bound.type = BOUND_STATEMENT_NONE;
    if (query_plan_build(&root, &bound) != NULL) return result;
    bound.type = BOUND_STATEMENT_DROP_TABLE;
    if (query_plan_build(&root, &bound) != NULL) return result;

    result = 0;
    return result;
}

/* ---------- Logging Helper ---------- */

void generate_output(int result, int test_num, char *test_desc) {
    int space = 40 - (int) strlen(test_desc);
    char *result_str = result == 0 ? "SUCCESS" : "ERROR";
    printf("TEST[%d]: %s - %*s\n", test_num, test_desc, space, result_str);
}

int main(void) {
    int result;

    result = test_plan_create_table_basic();
    generate_output(result, 0, "test_plan_create_table_basic");
    result = test_plan_drop_table_basic();
    generate_output(result, 1, "test_plan_drop_table_basic");
    result = test_plan_truncate_table_basic();
    generate_output(result, 2, "test_plan_truncate_table_basic");
    result = test_plan_alter_table_add_column();
    generate_output(result, 3, "test_plan_alter_table_add_column");
    result = test_plan_create_index_basic();
    generate_output(result, 4, "test_plan_create_index_basic");
    result = test_plan_create_index_composite();
    generate_output(result, 5, "test_plan_create_index_composite");
    result = test_plan_drop_index_basic();
    generate_output(result, 6, "test_plan_drop_index_basic");
    result = test_plan_build_invalid_inputs();
    generate_output(result, 7, "test_plan_build_invalid_inputs");

    return 0;
}
