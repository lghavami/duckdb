#include "test_capi_v2.hpp"
#include "duckdb/main/database.hpp"

#include <string>

namespace test_capi_v2 {

namespace {

// Create a window function on the connection with the given name.
duckdb_v2_window_function_handle MakeWindow(duckdb_v2_connection_handle conn, std::string_view name) {
	duckdb_v2_window_function_handle function = nullptr;
	REQUIRE(duckdb_v2_window_function_create(FactoryOf(conn), &function, nullptr) == DUCKDB_V2_ERROR_NONE);
	REQUIRE(duckdb_v2_window_function_set_name(function, name.data(), name.size(), nullptr) == DUCKDB_V2_ERROR_NONE);
	return function;
}

// The text of an error info, or an empty string if there is none.
std::string WindowErrorText(duckdb_v2_error_info_handle err) {
	const char *msg = nullptr;
	idx_t msg_length = 0;
	if (!err || duckdb_v2_error_info_get_text(err, &msg, &msg_length) != DUCKDB_V2_ERROR_NONE || !msg) {
		return std::string();
	}
	return std::string(msg, msg_length);
}

// The function's borrowed signature.
duckdb_v2_function_signature_handle WindowSigOf(duckdb_v2_window_function_handle function) {
	duckdb_v2_function_signature_handle sig = nullptr;
	REQUIRE(duckdb_v2_window_function_get_signature(function, &sig, nullptr) == DUCKDB_V2_ERROR_NONE);
	REQUIRE(sig != nullptr);
	return sig;
}

// Run a query producing a single INTEGER cell.
int32_t WindowQueryI32(duckdb_v2_connection_handle conn, std::string_view sql) {
	duckdb_v2_result_handle result = nullptr;
	REQUIRE(Query(conn, sql, &result) == DUCKDB_V2_ERROR_NONE);
	auto chunk = StepChunk(result);
	REQUIRE(chunk != nullptr);
	duckdb_v2_vector_handle vec = nullptr;
	duckdb_v2_data_chunk_get_vector(chunk, 0, &vec, nullptr);
	duckdb_v2_vector_view view {};
	duckdb_v2_vector_get_view(vec, &view, nullptr);
	auto out = static_cast<const int32_t *>(view.data)[SelAt(view.sel, 0)];
	duckdb_v2_data_chunk_destroy(&chunk);
	duckdb_v2_result_destroy(&result);
	return out;
}

// The number of window functions with the given name in the catalog.
int32_t WindowCatalogCount(duckdb_v2_connection_handle conn, std::string_view name) {
	auto sql = "SELECT count(*)::INTEGER FROM duckdb_functions() WHERE function_type = 'window' AND function_name = '" +
	           std::string(name) + "'";
	return WindowQueryI32(conn, sql);
}

// Register the function on the connection, expecting it to be rejected with a message containing `expected`.
void RequireRegisterRejected(duckdb_v2_connection_handle conn, duckdb_v2_window_function_handle function,
                             std::string_view expected) {
	duckdb_v2_error_info_handle err = nullptr;
	REQUIRE(duckdb_v2_connection_register_window_function(conn, function, &err) == DUCKDB_V2_ERROR_INPUT_INVALID);
	REQUIRE(err != nullptr);
	INFO(WindowErrorText(err));
	REQUIRE(WindowErrorText(err).find(expected) != std::string::npos);
	duckdb_v2_error_info_destroy(&err);
}

} // namespace

TEST_CASE("V2 window: null arguments and destroy null-safety", "[capi_v2][window_function]") {
	EnvFixture fx;

	duckdb_v2_window_function_handle function = nullptr;
	REQUIRE(duckdb_v2_window_function_create(nullptr, &function, nullptr) == DUCKDB_V2_ERROR_INPUT_INVALID);
	REQUIRE(function == nullptr);
	REQUIRE(duckdb_v2_window_function_create(fx.factory, nullptr, nullptr) == DUCKDB_V2_ERROR_INPUT_INVALID);

	REQUIRE(duckdb_v2_window_function_create(fx.factory, &function, nullptr) == DUCKDB_V2_ERROR_NONE);
	REQUIRE(duckdb_v2_window_function_set_name(function, nullptr, 1, nullptr) == DUCKDB_V2_ERROR_INPUT_INVALID);
	std::string_view invalid_name = "\x80";
	REQUIRE(duckdb_v2_window_function_set_name(function, invalid_name.data(), invalid_name.size(), nullptr) ==
	        DUCKDB_V2_ERROR_INPUT_INVALID);

	REQUIRE(duckdb_v2_window_function_destroy(&function) == DUCKDB_V2_ERROR_NONE);
	REQUIRE(function == nullptr);

	REQUIRE(duckdb_v2_window_function_destroy(nullptr) == DUCKDB_V2_ERROR_NONE);
	duckdb_v2_window_function_handle null_function = nullptr;
	REQUIRE(duckdb_v2_window_function_destroy(&null_function) == DUCKDB_V2_ERROR_NONE);
}

TEST_CASE("V2 window: set_name", "[capi_v2][window_function]") {
	EnvFixture fx;
	auto function = MakeWindow(fx.conn, "my_window");

	SECTION("valid names are accepted") {
		for (std::string_view name : {"w", "MixedCase", "with space", "with \"quote\"", "f\xC3\xBCnf"}) {
			REQUIRE(duckdb_v2_window_function_set_name(function, name.data(), name.size(), nullptr) ==
			        DUCKDB_V2_ERROR_NONE);
		}
	}

	SECTION("the length bounds the name, not a null terminator") {
		std::string_view padded = "my_window_with_suffix";
		REQUIRE(duckdb_v2_window_function_set_name(function, padded.data(), 9, nullptr) == DUCKDB_V2_ERROR_NONE);
		// An invalid byte past the length is never read.
		std::string_view trailing = "ok\x80";
		REQUIRE(duckdb_v2_window_function_set_name(function, trailing.data(), 2, nullptr) == DUCKDB_V2_ERROR_NONE);
	}

	SECTION("setting the name again succeeds") {
		std::string_view first = "first";
		std::string_view second = "second";
		REQUIRE(duckdb_v2_window_function_set_name(function, first.data(), first.size(), nullptr) ==
		        DUCKDB_V2_ERROR_NONE);
		REQUIRE(duckdb_v2_window_function_set_name(function, second.data(), second.size(), nullptr) ==
		        DUCKDB_V2_ERROR_NONE);
	}

	SECTION("an empty name is accepted by set_name") {
		REQUIRE(duckdb_v2_window_function_set_name(function, "", 0, nullptr) == DUCKDB_V2_ERROR_NONE);
		// A null pointer with length 0 is an empty string, not a null argument.
		REQUIRE(duckdb_v2_window_function_set_name(function, nullptr, 0, nullptr) == DUCKDB_V2_ERROR_NONE);
	}

	SECTION("a null handle is rejected") {
		std::string_view name = "my_window";
		duckdb_v2_error_info_handle err = nullptr;
		REQUIRE(duckdb_v2_window_function_set_name(nullptr, name.data(), name.size(), &err) ==
		        DUCKDB_V2_ERROR_INPUT_INVALID);
		REQUIRE(err != nullptr);
		REQUIRE(WindowErrorText(err).find("function") != std::string::npos);
		duckdb_v2_error_info_destroy(&err);
	}

	SECTION("a null name with a length is rejected") {
		duckdb_v2_error_info_handle err = nullptr;
		REQUIRE(duckdb_v2_window_function_set_name(function, nullptr, 3, &err) == DUCKDB_V2_ERROR_INPUT_INVALID);
		REQUIRE(err != nullptr);
		REQUIRE(WindowErrorText(err).find("name") != std::string::npos);
		duckdb_v2_error_info_destroy(&err);
	}

	SECTION("invalid UTF-8 is rejected") {
		duckdb_v2_error_info_handle err = nullptr;
		for (std::string_view name : {"\x80", "abc\xFF", "\xC3"}) {
			REQUIRE(duckdb_v2_window_function_set_name(function, name.data(), name.size(), &err) ==
			        DUCKDB_V2_ERROR_INPUT_INVALID);
			REQUIRE(WindowErrorText(err).find("UTF-8") != std::string::npos);
		}
		duckdb_v2_error_info_destroy(&err);
		// A rejected name leaves the function usable.
		std::string_view name = "after_error";
		REQUIRE(duckdb_v2_window_function_set_name(function, name.data(), name.size(), nullptr) ==
		        DUCKDB_V2_ERROR_NONE);
	}

	REQUIRE(duckdb_v2_window_function_destroy(&function) == DUCKDB_V2_ERROR_NONE);
	REQUIRE(function == nullptr);
}

TEST_CASE("V2 window: register function on a connection", "[capi_v2][window_function]") {
	EnvFixture fx;
	auto integer = MakeType(fx.factory, DUCKDB_V2_LOGICAL_TYPE_ID_INTEGER);

	SECTION("a named function with a return type is added to the catalog") {
		REQUIRE(WindowCatalogCount(fx.conn, "my_window") == 0);

		auto function = MakeWindow(fx.conn, "my_window");
		REQUIRE(duckdb_v2_function_signature_set_return_type(WindowSigOf(function), integer, nullptr) ==
		        DUCKDB_V2_ERROR_NONE);
		REQUIRE(duckdb_v2_connection_register_window_function(fx.conn, function, nullptr) == DUCKDB_V2_ERROR_NONE);
		REQUIRE(duckdb_v2_window_function_destroy(&function) == DUCKDB_V2_ERROR_NONE);

		// Destroying the handle does not remove the registered function.
		REQUIRE(WindowCatalogCount(fx.conn, "my_window") == 1);
	}

	SECTION("the catalog reports the return type") {
		auto function = MakeWindow(fx.conn, "my_window");
		REQUIRE(duckdb_v2_function_signature_set_return_type(WindowSigOf(function), integer, nullptr) ==
		        DUCKDB_V2_ERROR_NONE);
		REQUIRE(duckdb_v2_connection_register_window_function(fx.conn, function, nullptr) == DUCKDB_V2_ERROR_NONE);
		REQUIRE(duckdb_v2_window_function_destroy(&function) == DUCKDB_V2_ERROR_NONE);

		REQUIRE(WindowQueryI32(fx.conn, "SELECT count(*)::INTEGER FROM duckdb_functions() WHERE function_name = "
		                                "'my_window' AND return_type = 'INTEGER'") == 1);
	}

	SECTION("a missing name is rejected") {
		duckdb_v2_window_function_handle function = nullptr;
		REQUIRE(duckdb_v2_window_function_create(fx.factory, &function, nullptr) == DUCKDB_V2_ERROR_NONE);
		REQUIRE(duckdb_v2_function_signature_set_return_type(WindowSigOf(function), integer, nullptr) ==
		        DUCKDB_V2_ERROR_NONE);
		RequireRegisterRejected(fx.conn, function, "name");
		REQUIRE(duckdb_v2_window_function_destroy(&function) == DUCKDB_V2_ERROR_NONE);
	}

	SECTION("a missing return type is rejected") {
		auto function = MakeWindow(fx.conn, "my_window");
		RequireRegisterRejected(fx.conn, function, "Return type must be set");
		REQUIRE(duckdb_v2_window_function_destroy(&function) == DUCKDB_V2_ERROR_NONE);
		REQUIRE(WindowCatalogCount(fx.conn, "my_window") == 0);
	}

	SECTION("an ANY return type is rejected") {
		auto any = MakeType(fx.factory, DUCKDB_V2_LOGICAL_TYPE_ID_ANY);
		auto function = MakeWindow(fx.conn, "my_window");
		REQUIRE(duckdb_v2_function_signature_set_return_type(WindowSigOf(function), any, nullptr) ==
		        DUCKDB_V2_ERROR_NONE);
		RequireRegisterRejected(fx.conn, function, "concrete type");
		REQUIRE(duckdb_v2_window_function_destroy(&function) == DUCKDB_V2_ERROR_NONE);
		duckdb_v2_logical_type_destroy(&any);
		REQUIRE(WindowCatalogCount(fx.conn, "my_window") == 0);
	}

	SECTION("null arguments are rejected") {
		auto function = MakeWindow(fx.conn, "my_window");
		REQUIRE(duckdb_v2_connection_register_window_function(nullptr, function, nullptr) ==
		        DUCKDB_V2_ERROR_INPUT_INVALID);
		REQUIRE(duckdb_v2_connection_register_window_function(fx.conn, nullptr, nullptr) ==
		        DUCKDB_V2_ERROR_INPUT_INVALID);
		REQUIRE(duckdb_v2_window_function_destroy(&function) == DUCKDB_V2_ERROR_NONE);
	}

	duckdb_v2_logical_type_destroy(&integer);
}

namespace {

// What the extension entrypoint registers, and what it observed. Filled before the load and read after it: a REQUIRE
// inside the entrypoint would throw through the C boundary.
struct WindowExtensionCase {
	std::string name;
	DUCKDB_V2_LOGICAL_TYPE_ID return_type = DUCKDB_V2_LOGICAL_TYPE_ID_INVALID;
	bool null_function = false;
	bool ran = false;
	DUCKDB_V2_ERROR rc = DUCKDB_V2_ERROR_API;
	std::string message;
};

WindowExtensionCase window_extension_case;

void WindowExtensionEntrypoint(duckdb_v2_extension_input *input) {
	auto &test_case = window_extension_case;
	test_case.ran = true;
	duckdb_v2_factory_handle factory = nullptr;
	if (duckdb_v2_context_get_factory(input->context, &factory, nullptr) != DUCKDB_V2_ERROR_NONE) {
		return;
	}
	duckdb_v2_window_function_handle function = nullptr;
	if (duckdb_v2_window_function_create(factory, &function, nullptr) != DUCKDB_V2_ERROR_NONE) {
		return;
	}
	duckdb_v2_window_function_set_name(function, test_case.name.data(), test_case.name.size(), nullptr);
	if (test_case.return_type != DUCKDB_V2_LOGICAL_TYPE_ID_INVALID) {
		duckdb_v2_logical_type_handle type = nullptr;
		duckdb_v2_function_signature_handle sig = nullptr;
		duckdb_v2_factory_create_type_from_id(factory, test_case.return_type, nullptr, nullptr, nullptr, 0, &type,
		                                      nullptr);
		duckdb_v2_window_function_get_signature(function, &sig, nullptr);
		duckdb_v2_function_signature_set_return_type(sig, type, nullptr);
		duckdb_v2_logical_type_destroy(&type);
	}

	duckdb_v2_error_info_handle err = nullptr;
	test_case.rc = duckdb_v2_extension_register_window_function(input->extension,
	                                                            test_case.null_function ? nullptr : function, &err);
	test_case.message = WindowErrorText(err);
	duckdb_v2_error_info_destroy(&err);
	duckdb_v2_window_function_destroy(&function);
}

// Load an extension whose entrypoint registers the function described by `test_case`.
void LoadWindowExtension(duckdb::DuckDB &db, WindowExtensionCase test_case) {
	window_extension_case = std::move(test_case);
	db.LoadStaticCAPIExtensionV2("window_test_extension", WindowExtensionEntrypoint);
	REQUIRE(window_extension_case.ran);
}

int64_t WindowCatalogCount(duckdb::Connection &con, const std::string &name) {
	auto result = con.Query("SELECT count(*) FROM duckdb_functions() WHERE function_type = 'window' AND "
	                        "function_name = '" +
	                        name + "'");
	REQUIRE_NO_FAIL(*result);
	return result->Collection().GetValue(0, 0).GetValue<int64_t>();
}

} // namespace

TEST_CASE("V2 window: register function for an extension", "[capi_v2][window_function]") {
	duckdb::DuckDB db(nullptr);
	duckdb::Connection con(db);
	WindowExtensionCase test_case;
	test_case.name = "my_window";
	test_case.return_type = DUCKDB_V2_LOGICAL_TYPE_ID_INTEGER;

	SECTION("a named function with a return type is added to the catalog") {
		REQUIRE(WindowCatalogCount(con, "my_window") == 0);
		LoadWindowExtension(db, test_case);
		REQUIRE(window_extension_case.rc == DUCKDB_V2_ERROR_NONE);
		REQUIRE(WindowCatalogCount(con, "my_window") == 1);
	}

	SECTION("the catalog reports the return type") {
		LoadWindowExtension(db, test_case);
		REQUIRE(window_extension_case.rc == DUCKDB_V2_ERROR_NONE);
		auto result = con.Query("SELECT return_type FROM duckdb_functions() WHERE function_name = 'my_window'");
		REQUIRE(CHECK_COLUMN(result, 0, {"INTEGER"}));
	}

	SECTION("a missing name is rejected") {
		test_case.name = "";
		LoadWindowExtension(db, test_case);
		REQUIRE(window_extension_case.rc == DUCKDB_V2_ERROR_INPUT_INVALID);
		REQUIRE(window_extension_case.message.find("name") != std::string::npos);
	}

	SECTION("a missing return type is rejected") {
		test_case.return_type = DUCKDB_V2_LOGICAL_TYPE_ID_INVALID;
		LoadWindowExtension(db, test_case);
		REQUIRE(window_extension_case.rc == DUCKDB_V2_ERROR_INPUT_INVALID);
		REQUIRE(window_extension_case.message.find("Return type must be set") != std::string::npos);
		REQUIRE(WindowCatalogCount(con, "my_window") == 0);
	}

	SECTION("an ANY return type is rejected") {
		test_case.return_type = DUCKDB_V2_LOGICAL_TYPE_ID_ANY;
		LoadWindowExtension(db, test_case);
		REQUIRE(window_extension_case.rc == DUCKDB_V2_ERROR_INPUT_INVALID);
		REQUIRE(window_extension_case.message.find("concrete type") != std::string::npos);
		REQUIRE(WindowCatalogCount(con, "my_window") == 0);
	}

	SECTION("null arguments are rejected") {
		test_case.null_function = true;
		LoadWindowExtension(db, test_case);
		REQUIRE(window_extension_case.rc == DUCKDB_V2_ERROR_INPUT_INVALID);

		EnvFixture fx;
		auto function = MakeWindow(fx.conn, "my_window");
		REQUIRE(duckdb_v2_extension_register_window_function(nullptr, function, nullptr) ==
		        DUCKDB_V2_ERROR_INPUT_INVALID);
		REQUIRE(duckdb_v2_window_function_destroy(&function) == DUCKDB_V2_ERROR_NONE);
	}
}

} // namespace test_capi_v2
