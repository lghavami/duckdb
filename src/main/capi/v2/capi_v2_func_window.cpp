#include "duckdb/main/capi_v2/capi_v2_internal.hpp"
#include "duckdb/parser/parsed_data/create_window_function_info.hpp"
#include "duckdb/main/capi_v2/capi_v2_function_internal.hpp"
#include "duckdb/catalog/catalog.hpp"

namespace duckdb::capiv2 {
namespace {

class CV2WindowFunction {
public:
	explicit CV2WindowFunction(DatabaseInstance &db) : db(db) {
		properties.SetFallible();
	}

	//! Validates the configuration and builds the window function to register on the `target` DatabaseInstance.
	WindowFunction Build(DatabaseInstance &target) const {
		CheckRegistrationTarget(db, target, "window function");
		if (name.empty()) {
			throw InvalidInputException("Function name cannot be empty.");
		}
		const auto &return_type = signature.GetReturnType();
		if (return_type.id() == LogicalTypeId::INVALID) {
			throw InvalidInputException("Return type must be set for the function.");
		}
		if (return_type.id() == LogicalTypeId::ANY || !return_type.IsComplete()) {
			throw InvalidInputException("Return type must be a fully defined concrete type.");
			// allow ANY later
		}
		signature.Verify();

		WindowFunction function(name, {}, return_type, ExpressionType::WINDOW_FUNCTION);
		function.GetSignature() = signature;
		return function;
	}

	DatabaseInstance &db;
	Identifier name;
	FunctionSignature signature;
	WindowFunctionProperties properties;
	Identifier schema = Identifier::DefaultSchema();
	CV2FunctionDocs docs;
};

} // namespace

auto Convert(duckdb_v2_window_function_handle ptr) -> CV2WindowFunction * {
	return reinterpret_cast<CV2WindowFunction *>(ptr);
}
auto Convert(CV2WindowFunction *ptr) -> duckdb_v2_window_function_handle {
	return reinterpret_cast<duckdb_v2_window_function_handle>(ptr);
}

} // namespace duckdb::capiv2

//----------------------------------------------------------------------------------------------------------------------
// Public Functions
//----------------------------------------------------------------------------------------------------------------------

using namespace duckdb::capiv2;

DUCKDB_V2_ERROR duckdb_v2_window_function_create(duckdb_v2_factory_handle factory,
                                                 duckdb_v2_window_function_handle *function,
                                                 duckdb_v2_error_info_handle *err) {
	DUCKDB_CHECK_ARG(factory);
	DUCKDB_CHECK_ARG(function);

	return WithErrorHandler(err, [&]() {
		// TODO: see how factory is used for duckdb_v2_scalar_function_create()
		auto result = duckdb::make_uniq<CV2WindowFunction>(Convert(factory)->GetDatabase());
		*function = Convert(result.release());
	});
}

DUCKDB_V2_ERROR duckdb_v2_window_function_set_name(duckdb_v2_window_function_handle function, const char *name,
                                                   idx_t name_length, duckdb_v2_error_info_handle *err) {
	DUCKDB_CHECK_ARG(function);
	DUCKDB_CHECK_STR_ARG(name, name_length);

	return WithErrorHandler(
	    err, [&]() { Convert(function)->name = duckdb::Identifier(ConvertIdentifierName(name, name_length)); });
}

DUCKDB_V2_ERROR duckdb_v2_window_function_get_signature(duckdb_v2_window_function_handle function,
                                                        duckdb_v2_function_signature_handle *sig,
                                                        duckdb_v2_error_info_handle *err) {
	DUCKDB_CHECK_ARG(function);
	DUCKDB_CHECK_ARG(sig);
	return WithErrorHandler(err, [&]() { *sig = Convert(&Convert(function)->signature); });
}

DUCKDB_V2_ERROR duckdb_v2_connection_register_window_function(duckdb_v2_connection_handle conn,
                                                              duckdb_v2_window_function_handle function,
                                                              duckdb_v2_error_info_handle *err) {
	DUCKDB_CHECK_ARG(conn);
	DUCKDB_CHECK_ARG(function);
	return WithErrorHandler(err, [&]() {
		auto &context = *Convert(conn)->context;
		context.RunFunctionInTransaction([&]() {
			auto &self = *Convert(function);
			auto info = duckdb::CreateWindowFunctionInfo(self.Build(*context.db));
			info.SetQualifiedName(
			    duckdb::QualifiedName(info.GetQualifiedName().Catalog(), self.schema, info.GetFunctionName()));
			self.docs.AddTo(self.signature, info);
			info.on_conflict = duckdb::OnCreateConflict::ALTER_ON_CONFLICT;
			auto &catalog = duckdb::Catalog::GetSystemCatalog(context);
			catalog.CreateFunction(context, info);
		});
	});
}

DUCKDB_V2_ERROR duckdb_v2_extension_register_window_function(duckdb_v2_extension_handle extension,
                                                             duckdb_v2_window_function_handle function,
                                                             duckdb_v2_error_info_handle *err) {
	DUCKDB_CHECK_ARG(extension);
	DUCKDB_CHECK_ARG(function);
	return WithErrorHandler(err, [&]() {
		auto &self = *Convert(function);
		auto &loader = GetExtensionLoader(extension);
		duckdb::CreateWindowFunctionInfo info(self.Build(loader.GetDatabaseInstance()));
		info.SetQualifiedName(
		    duckdb::QualifiedName(info.GetQualifiedName().Catalog(), self.schema, info.GetFunctionName()));
		self.docs.AddTo(self.signature, info);
		info.on_conflict = duckdb::OnCreateConflict::ALTER_ON_CONFLICT;
		loader.RegisterFunction(std::move(info));
	});
}

DUCKDB_V2_ERROR duckdb_v2_window_function_destroy(duckdb_v2_window_function_handle *function) {
	return WithErrorHandler(nullptr, [&]() {
		if (!function) {
			return;
		}
		if (*function) {
			delete Convert(*function);
			*function = nullptr;
		}
	});
}
