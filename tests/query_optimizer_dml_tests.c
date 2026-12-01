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
#include "../include/query_optimizer.h"
#include "../src/query_optimizer/query_optimizer_utils.h"


#define ASSERT(condition) \
    if (!(condition)) { \
        goto cleanup;  \
    }


/* ---------- Helpers ---------- */

typedef struct binder_test_fixture {
    Database db;

    Table tables[2];
    Table *table_ptrs[2];

    Schema schemas[2];

    Column employee_columns[4];
    Column department_columns[3];

    Column *employee_column_ptrs[4];
    Column *department_column_ptrs[3];

    BindingRelation relations[2];
    BindingContext context;
} BinderTestFixture;

// Initialize test table's column
static void init_test_column(Column *column, const char *name, DataType type) {
    memset(column, 0, sizeof(Column));
    snprintf(column->name, sizeof(column->name), "%s", name);
    column->type = type;
}

// Initialize fixture
static void init_binder_fixture(BinderTestFixture *fixture) {
    memset(fixture, 0, sizeof(BinderTestFixture));

    // Employees table columns
    init_test_column(&fixture->employee_columns[0], "id", INTEGER);
    init_test_column(&fixture->employee_columns[1], "name", VARCHAR);
    init_test_column(&fixture->employee_columns[2], "salary", DOUBLE);
    init_test_column(&fixture->employee_columns[3], "department_id", INTEGER);
    
    // Departments table columns
    init_test_column(&fixture->department_columns[0], "id", INTEGER);
    init_test_column(&fixture->department_columns[1], "name", VARCHAR);
    init_test_column(&fixture->department_columns[2], "budget", DOUBLE);

    // Set up column pointer arrays
    for (uint32_t i = 0; i < 4; i++) {
        fixture->employee_column_ptrs[i] = &fixture->employee_columns[i];
    }

    for (uint32_t i = 0; i < 3; i++) {
        fixture->department_column_ptrs[i] = &fixture->department_columns[i];
    }

    // Employees schema
    fixture->schemas[0].columns = fixture->employee_column_ptrs;
    fixture->schemas[0].num_columns = 4;
    
    // Departments schema
    fixture->schemas[1].columns = fixture->department_column_ptrs;
    fixture->schemas[1].num_columns = 3;

    // Tables
    snprintf(fixture->tables[0].name, sizeof(fixture->tables[0].name), "%s", "employees");
    snprintf(fixture->tables[1].name, sizeof(fixture->tables[1].name), "%s", "departments");

    fixture->tables[0].table_schema = &fixture->schemas[0];
    fixture->tables[1].table_schema = &fixture->schemas[1];

    // Register tables in the test database
    fixture->table_ptrs[0] = &fixture->tables[0];
    fixture->table_ptrs[1] = &fixture->tables[1];

    fixture->db.tables = fixture->table_ptrs;
    fixture->db.table_count = 2;

    // Binding context starts without registered relations.
    // bind_select() registers them through FROM and JOIN.
    fixture->context.db = &fixture->db;
    fixture->context.relations = NULL;
    fixture->context.num_relations = 0;
    fixture->context.aggregate_depth = 0;
    fixture->context.current_clause = BIND_CLAUSE_SELECT;
}

static void cleanup_binder_fixture(BinderTestFixture *fixture, BoundStatement *statement) {
    if (statement) {
        bound_statement_free(statement);
    }

    if (fixture) {
        free(fixture->context.relations);
        fixture->context.relations = NULL;
        fixture->context.num_relations = 0;
    }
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

/* ---------- DML Query Planner Fixture ---------- */

typedef struct dml_planner_test_fixture {
    BinderTestFixture binder;
    Parser *parser;
    ASTNode *root;
    BoundStatement bound;
    QueryPlan *plan;
} DMLPlannerTestFixture;

static void init_dml_planner_fixture(DMLPlannerTestFixture *fixture) {
    memset(fixture, 0, sizeof(*fixture));
    init_binder_fixture(&fixture->binder);
}

static void cleanup_dml_planner_fixture(DMLPlannerTestFixture *fixture) {
    if (!fixture) {
        return;
    }

    // PlanNodes may borrow AST/binder/database metadata.
    query_plan_free(fixture->plan);
    bound_statement_free(&fixture->bound);
    cleanup_binder_fixture(&fixture->binder, NULL);
    free_test_parser(fixture->parser, fixture->root);
}

/* ---------- DML query planner tests ---------- */
int test_plan_insert_basic() {
    int result = 1;

    DMLPlannerTestFixture fixture = {0};

    TestToken tokens[] = {
        {"INSERT", KEYWORD}, {"INTO", KEYWORD}, {"employees", IDENTIFIER},
        {"VALUES", KEYWORD}, {"(", PUNCTUATION}, {"1", NUMBER}, {",", PUNCTUATION},
        {"'Alice'", STRING}, {",", PUNCTUATION}, {"2500.0", NUMBER},
        {",", PUNCTUATION}, {"10", NUMBER}, {")", PUNCTUATION}, {";", PUNCTUATION}
    };

    init_dml_planner_fixture(&fixture);

    // Parse the token array into an AST
    fixture.parser = create_test_parser(tokens, ARRAY_SIZE(tokens));
    ASSERT(fixture.parser != NULL);

    fixture.root = parse(fixture.parser);
    ASSERT(fixture.root != NULL);
    ASSERT(fixture.root->type == AST_INSERT);

    // Bind through the generic semantic binder
    ASSERT(bind_statement(fixture.root, &fixture.binder.db, &fixture.bound));
    ASSERT(fixture.bound.type == BOUND_STATEMENT_INSERT);

    // Build the plan through the public planner entry point
    fixture.plan = query_plan_build(fixture.root, &fixture.bound);
    ASSERT(fixture.plan != NULL);
    ASSERT(fixture.plan->root != NULL);

    // An INSERT VALUES plan consists of exactly one root node
    ASSERT(fixture.plan->amount_plan_nodes == 1);
    ASSERT(fixture.plan->root->type == PLAN_INSERT);
    ASSERT(fixture.plan->root->estimated_cost == 0);
    ASSERT(fixture.plan->root->parent == NULL);
    ASSERT(fixture.plan->root->left == NULL);
    ASSERT(fixture.plan->root->right == NULL);
    ASSERT(fixture.bound.data.insertion.table == &fixture.binder.tables[0]);
    ASSERT(fixture.plan->root->operation.plan_insert.table == fixture.bound.data.insertion.table);
    ASSERT(fixture.bound.data.insertion.values != NULL);
    ASSERT(fixture.bound.data.insertion.num_values == 4);
    ASSERT(fixture.plan->root->operation.plan_insert.num_values == 4);
    ASSERT(fixture.plan->root->operation.plan_insert.values == fixture.bound.data.insertion.values);
    for (uint32_t i = 0; i < 4; i++) {
        ASSERT(fixture.plan->root->operation.plan_insert.values[i].expression ==
               fixture.root->node_contents.insert.values->values[i]);
    }
    ASSERT(fixture.binder.db.table_count == 2);

    result = 0;
cleanup:
    cleanup_dml_planner_fixture(&fixture);
    return result;
}

int test_plan_insert_reordered_columns() {
    int result = 1;

    DMLPlannerTestFixture fixture = {0};

    TestToken tokens[] = {
        {"INSERT", KEYWORD}, {"INTO", KEYWORD}, {"employees", IDENTIFIER},
        {"(", PUNCTUATION}, {"salary", IDENTIFIER}, {",", PUNCTUATION},
        {"name", IDENTIFIER}, {",", PUNCTUATION}, {"id", IDENTIFIER},
        {",", PUNCTUATION}, {"department_id", IDENTIFIER}, {")", PUNCTUATION},
        {"VALUES", KEYWORD}, {"(", PUNCTUATION}, {"2500.0", NUMBER},
        {",", PUNCTUATION}, {"'Alice'", STRING}, {",", PUNCTUATION},
        {"1", NUMBER}, {",", PUNCTUATION}, {"10", NUMBER},
        {")", PUNCTUATION}, {";", PUNCTUATION}
    };

    init_dml_planner_fixture(&fixture);

    // Parse the token array into an AST
    fixture.parser = create_test_parser(tokens, ARRAY_SIZE(tokens));
    ASSERT(fixture.parser != NULL);

    fixture.root = parse(fixture.parser);
    ASSERT(fixture.root != NULL);
    ASSERT(fixture.root->type == AST_INSERT);

    // Bind through the generic semantic binder
    ASSERT(bind_statement(fixture.root, &fixture.binder.db, &fixture.bound));
    ASSERT(fixture.bound.type == BOUND_STATEMENT_INSERT);

    // Build the plan through the public planner entry point
    fixture.plan = query_plan_build(fixture.root, &fixture.bound);
    ASSERT(fixture.plan != NULL);
    ASSERT(fixture.plan->root != NULL);

    // An INSERT VALUES plan consists of exactly one root node
    ASSERT(fixture.plan->amount_plan_nodes == 1);
    ASSERT(fixture.plan->root->type == PLAN_INSERT);
    ASSERT(fixture.plan->root->estimated_cost == 0);
    ASSERT(fixture.plan->root->parent == NULL);
    ASSERT(fixture.plan->root->left == NULL);
    ASSERT(fixture.plan->root->right == NULL);
    ASSERT(fixture.bound.data.insertion.table == &fixture.binder.tables[0]);
    ASSERT(fixture.plan->root->operation.plan_insert.table == fixture.bound.data.insertion.table);
    ASSERT(fixture.bound.data.insertion.values != NULL);
    ASSERT(fixture.bound.data.insertion.num_values == 4);
    ASSERT(fixture.plan->root->operation.plan_insert.num_values == 4);
    ASSERT(fixture.plan->root->operation.plan_insert.values == fixture.bound.data.insertion.values);
    ASSERT(fixture.plan->root->operation.plan_insert.values[0].expression ==
           fixture.root->node_contents.insert.values->values[2]);
    ASSERT(fixture.plan->root->operation.plan_insert.values[1].expression ==
           fixture.root->node_contents.insert.values->values[1]);
    ASSERT(fixture.plan->root->operation.plan_insert.values[2].expression ==
           fixture.root->node_contents.insert.values->values[0]);
    ASSERT(fixture.plan->root->operation.plan_insert.values[3].expression ==
           fixture.root->node_contents.insert.values->values[3]);
    ASSERT(fixture.binder.db.table_count == 2);

    result = 0;
cleanup:
    cleanup_dml_planner_fixture(&fixture);
    return result;
}

int test_plan_insert_partial_columns() {
    int result = 1;

    DMLPlannerTestFixture fixture = {0};

    TestToken tokens[] = {
        {"INSERT", KEYWORD}, {"INTO", KEYWORD}, {"employees", IDENTIFIER},
        {"(", PUNCTUATION}, {"id", IDENTIFIER}, {",", PUNCTUATION},
        {"name", IDENTIFIER}, {")", PUNCTUATION},
        {"VALUES", KEYWORD}, {"(", PUNCTUATION}, {"1", NUMBER},
        {",", PUNCTUATION}, {"'Alice'", STRING}, {")", PUNCTUATION},
        {";", PUNCTUATION}
    };

    init_dml_planner_fixture(&fixture);

    // Parse the token array into an AST
    fixture.parser = create_test_parser(tokens, ARRAY_SIZE(tokens));
    ASSERT(fixture.parser != NULL);

    fixture.root = parse(fixture.parser);
    ASSERT(fixture.root != NULL);
    ASSERT(fixture.root->type == AST_INSERT);

    // Bind through the generic semantic binder
    ASSERT(bind_statement(fixture.root, &fixture.binder.db, &fixture.bound));
    ASSERT(fixture.bound.type == BOUND_STATEMENT_INSERT);

    // Build the plan through the public planner entry point
    fixture.plan = query_plan_build(fixture.root, &fixture.bound);
    ASSERT(fixture.plan != NULL);
    ASSERT(fixture.plan->root != NULL);

    // An INSERT VALUES plan consists of exactly one root node
    ASSERT(fixture.plan->amount_plan_nodes == 1);
    ASSERT(fixture.plan->root->type == PLAN_INSERT);
    ASSERT(fixture.plan->root->estimated_cost == 0);
    ASSERT(fixture.plan->root->parent == NULL);
    ASSERT(fixture.plan->root->left == NULL);
    ASSERT(fixture.plan->root->right == NULL);
    ASSERT(fixture.bound.data.insertion.table == &fixture.binder.tables[0]);
    ASSERT(fixture.plan->root->operation.plan_insert.table == fixture.bound.data.insertion.table);
    ASSERT(fixture.bound.data.insertion.values != NULL);
    ASSERT(fixture.bound.data.insertion.num_values == 4);
    ASSERT(fixture.plan->root->operation.plan_insert.num_values == 4);
    ASSERT(fixture.plan->root->operation.plan_insert.values == fixture.bound.data.insertion.values);
    ASSERT(fixture.plan->root->operation.plan_insert.values[0].kind == BOUND_INSERT_EXPRESSION);
    ASSERT(fixture.plan->root->operation.plan_insert.values[0].expression ==
           fixture.root->node_contents.insert.values->values[0]);
    ASSERT(fixture.plan->root->operation.plan_insert.values[1].kind == BOUND_INSERT_EXPRESSION);
    ASSERT(fixture.plan->root->operation.plan_insert.values[1].expression ==
           fixture.root->node_contents.insert.values->values[1]);
    ASSERT(fixture.plan->root->operation.plan_insert.values[2].kind == BOUND_INSERT_NULL);
    ASSERT(fixture.plan->root->operation.plan_insert.values[2].expression == NULL);
    ASSERT(fixture.plan->root->operation.plan_insert.values[3].kind == BOUND_INSERT_NULL);
    ASSERT(fixture.plan->root->operation.plan_insert.values[3].expression == NULL);
    ASSERT(fixture.binder.db.table_count == 2);

    result = 0;
cleanup:
    cleanup_dml_planner_fixture(&fixture);
    return result;
}

int test_plan_insert_invalid_inputs() {
    int result = 1;

    DMLPlannerTestFixture fixture = {0};

    TestToken tokens[] = {
        {"INSERT", KEYWORD}, {"INTO", KEYWORD}, {"employees", IDENTIFIER},
        {"VALUES", KEYWORD}, {"(", PUNCTUATION}, {"1", NUMBER}, {",", PUNCTUATION},
        {"'Alice'", STRING}, {",", PUNCTUATION}, {"2500.0", NUMBER},
        {",", PUNCTUATION}, {"10", NUMBER}, {")", PUNCTUATION}, {";", PUNCTUATION}
    };

    init_dml_planner_fixture(&fixture);

    // Parse the token array into an AST
    fixture.parser = create_test_parser(tokens, ARRAY_SIZE(tokens));
    ASSERT(fixture.parser != NULL);

    fixture.root = parse(fixture.parser);
    ASSERT(fixture.root != NULL);
    ASSERT(fixture.root->type == AST_INSERT);

    // Bind through the generic semantic binder
    ASSERT(bind_statement(fixture.root, &fixture.binder.db, &fixture.bound));
    ASSERT(fixture.bound.type == BOUND_STATEMENT_INSERT);

    PlanNodeCreationContext context = {
        .root = fixture.root,
        .bound_output = &fixture.bound
    };

    fixture.plan = query_plan_init();
    ASSERT(fixture.plan != NULL);

    // Invalid top-level arguments must be rejected
    ASSERT(!build_plan_insert(NULL, &context));
    ASSERT(!build_plan_insert(fixture.plan, NULL));

    PlanNodeCreationContext invalid_context = context;
    invalid_context.root = NULL;
    ASSERT(!build_plan_insert(fixture.plan, &invalid_context));

    invalid_context = context;
    invalid_context.bound_output = NULL;
    ASSERT(!build_plan_insert(fixture.plan, &invalid_context));

    // Reject a bound statement of a different type
    BoundStatement mismatched_bound = {0};
    mismatched_bound.type = BOUND_STATEMENT_DELETE;
    invalid_context = context;
    invalid_context.bound_output = &mismatched_bound;
    ASSERT(!build_plan_insert(fixture.plan, &invalid_context));

    // The INSERT initializer requires a resolved destination table
    Table *original_table = fixture.bound.data.insertion.table;
    fixture.bound.data.insertion.table = NULL;
    ASSERT(!build_plan_insert(fixture.plan, &context));
    fixture.bound.data.insertion.table = original_table;

    // A nonzero value count requires an allocated bound values array
    BoundInsertValue *original_values = fixture.bound.data.insertion.values;
    fixture.bound.data.insertion.values = NULL;
    ASSERT(!build_plan_insert(fixture.plan, &context));
    fixture.bound.data.insertion.values = original_values;

    // Failed planning must leave the plan unchanged
    ASSERT(fixture.plan->root == NULL);
    ASSERT(fixture.plan->amount_plan_nodes == 0);

    result = 0;
cleanup:
    cleanup_dml_planner_fixture(&fixture);
    return result;
}

int test_plan_insert_nonempty_plan() {
    int result = 1;

    DMLPlannerTestFixture fixture = {0};

    TestToken tokens[] = {
        {"INSERT", KEYWORD}, {"INTO", KEYWORD}, {"employees", IDENTIFIER},
        {"VALUES", KEYWORD}, {"(", PUNCTUATION}, {"1", NUMBER}, {",", PUNCTUATION},
        {"'Alice'", STRING}, {",", PUNCTUATION}, {"2500.0", NUMBER},
        {",", PUNCTUATION}, {"10", NUMBER}, {")", PUNCTUATION}, {";", PUNCTUATION}
    };

    init_dml_planner_fixture(&fixture);

    // Parse the token array into an AST
    fixture.parser = create_test_parser(tokens, ARRAY_SIZE(tokens));
    ASSERT(fixture.parser != NULL);

    fixture.root = parse(fixture.parser);
    ASSERT(fixture.root != NULL);
    ASSERT(fixture.root->type == AST_INSERT);

    // Bind through the generic semantic binder
    ASSERT(bind_statement(fixture.root, &fixture.binder.db, &fixture.bound));
    ASSERT(fixture.bound.type == BOUND_STATEMENT_INSERT);

    PlanNodeCreationContext context = {
        .root = fixture.root,
        .bound_output = &fixture.bound
    };

    // Build an existing plan before attempting another INSERT
    fixture.plan = query_plan_build(fixture.root, &fixture.bound);
    ASSERT(fixture.plan != NULL);
    ASSERT(fixture.plan->root != NULL);
    ASSERT(fixture.plan->amount_plan_nodes == 1);

    PlanNode *original_root = fixture.plan->root;
    ASSERT(!build_plan_insert(fixture.plan, &context));
    ASSERT(fixture.plan->root == original_root);
    ASSERT(fixture.plan->amount_plan_nodes == 1);

    // A nonzero node count also invalidates a plan with no root
    query_plan_free(fixture.plan);
    fixture.plan = query_plan_init();
    ASSERT(fixture.plan != NULL);
    fixture.plan->amount_plan_nodes = 1;

    ASSERT(!build_plan_insert(fixture.plan, &context));
    ASSERT(fixture.plan->root == NULL);
    ASSERT(fixture.plan->amount_plan_nodes == 1);

    fixture.plan->amount_plan_nodes = 0;

    result = 0;
cleanup:
    cleanup_dml_planner_fixture(&fixture);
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

    result = test_plan_insert_basic();
    generate_output(result, 0, "test_plan_insert_basic");
    result = test_plan_insert_reordered_columns();
    generate_output(result, 1, "test_plan_insert_reordered_columns");
    result = test_plan_insert_partial_columns();
    generate_output(result, 2, "test_plan_insert_partial_columns");
    result = test_plan_insert_invalid_inputs();
    generate_output(result, 3, "test_plan_insert_invalid_inputs");
    result = test_plan_insert_nonempty_plan();
    generate_output(result, 4, "test_plan_insert_nonempty_plan");

    return 0;
}
