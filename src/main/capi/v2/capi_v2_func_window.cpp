#include "duckdb/main/capi_v2/capi_v2_internal.hpp"
#include "duckdb/parser/parsed_data/create_window_function_info.hpp"
#include "duckdb/main/capi_v2/capi_v2_function_internal.hpp"
#include "duckdb/catalog/catalog.hpp"
#include "duckdb/function/window/window_executor.hpp"
#include "duckdb/planner/expression/bound_window_expression.hpp"

namespace duckdb::capiv2 {
namespace {
struct CV2WindowBindInfo;
struct CV2WindowEvalInfo;
class CV2WindowFunction;

} // namespace

auto Convert(duckdb_v2_window_function_handle ptr) -> CV2WindowFunction * {
	return reinterpret_cast<CV2WindowFunction *>(ptr);
}

auto Convert(duckdb_v2_window_function_bind_info_handle ptr) -> CV2WindowBindInfo * {
	return reinterpret_cast<CV2WindowBindInfo *>(ptr);
}

auto Convert(duckdb_v2_window_function_eval_info_handle ptr) -> CV2WindowEvalInfo * {
	return reinterpret_cast<CV2WindowEvalInfo *>(ptr);
}

auto Convert(CV2WindowFunction *ptr) -> duckdb_v2_window_function_handle {
	return reinterpret_cast<duckdb_v2_window_function_handle>(ptr);
}

auto Convert(CV2WindowBindInfo *ptr) -> duckdb_v2_window_function_bind_info_handle {
	return reinterpret_cast<duckdb_v2_window_function_bind_info_handle>(ptr);
}

auto Convert(CV2WindowEvalInfo *ptr) -> duckdb_v2_window_function_eval_info_handle {
	return reinterpret_cast<duckdb_v2_window_function_eval_info_handle>(ptr);
}

namespace {

struct CV2WindowBindInfo {
	// put any window-specific stuff (that you might need at bind time) here
};

struct CV2WindowEvalInfo {
	void *in_user_data = nullptr;
	void *in_bind_data = nullptr;

	DataChunk *eval_chunk = nullptr;
	const vector<column_t> *child_idx = nullptr;
	DataChunk *bounds = nullptr;
	idx_t row_idx = 0;
	Vector *result = nullptr;
};

class CV2WindowFunctionInfo : public WindowFunctionInfo {
public:
	duckdb_v2_window_function_bind_callback_fn bind_cb = nullptr;
	duckdb_v2_window_function_evaluate_callback_fn eval_cb = nullptr;
	shared_ptr<CV2UserData> user_data = nullptr;
};

class CV2WindowFunctionData : public FunctionData {
public:
	shared_ptr<CV2UserData> handle;

	auto Copy() const -> unique_ptr<FunctionData> override {
		auto copy = make_uniq<CV2WindowFunctionData>();
		copy->handle = handle;
		return std::move(copy);
	}

	auto Equals(const FunctionData &other) const -> bool override {
		const auto &other_data = other.Cast<CV2WindowFunctionData>();
		return handle && other_data.handle && handle->Equals(*other_data.handle);
	}
};

static auto CV2WindowBind(BindWindowFunctionInput &input) -> unique_ptr<FunctionData> {
	const auto &info = input.GetBoundFunction().GetExtraFunctionInfo().Cast<CV2WindowFunctionInfo>();
	auto result = make_uniq<CV2WindowFunctionData>();

	CV2ExpressionBindInfo bind_info(input.GetBoundFunction(), info.user_data ? info.user_data->GetData() : nullptr,
	                                input);
	CV2WindowBindInfo result_info;
	CV2CallbackContext callback_context(input.GetClientContext());
	CV2ErrorInfo err = {};
	auto err_ptr = Convert(&err);
	info.bind_cb(Convert(&bind_info), Convert(&result_info), Convert(&callback_context), &err_ptr);

	if (bind_info.out_bind_data) {
		result->handle = std::move(bind_info.out_bind_data);
	}

	if (err.HasError()) {
		err.ThrowAsException();
	}

	return std::move(result);
}

static auto CV2WindowEval(ExecutionContext &context, DataChunk &eval_chunk, DataChunk &bounds, Vector &result,
                          idx_t row_idx, OperatorSinkInput &sink) {
	auto &gstate = sink.global_state.Cast<WindowExecutorGlobalState>();
	auto &wexpr = gstate.executor.wexpr;
	const auto &info = wexpr.WindowFunction()->GetExtraFunctionInfo().Cast<CV2WindowFunctionInfo>();
	auto &bind_data = wexpr.BindInfo();

	CV2WindowEvalInfo eval_info;
	if (bind_data) {
		const auto &handle = bind_data->Cast<CV2WindowFunctionData>().handle;
		eval_info.in_bind_data = handle ? handle->GetData() : nullptr;
	}
	eval_info.in_user_data = info.user_data ? info.user_data->GetData() : nullptr;
	eval_info.eval_chunk = &eval_chunk;
	eval_info.child_idx = &gstate.executor.child_idx;
	eval_info.bounds = &bounds;
	eval_info.row_idx = row_idx;
	eval_info.result = &result;

	CV2CallbackContext callback_context(context.client);
	CV2ErrorInfo err = {};
	auto err_ptr = Convert(&err);
	info.eval_cb(Convert(&eval_info), Convert(&callback_context), &err_ptr);

	if (err.HasError()) {
		err.ThrowAsException();
	}
}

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
		if (info.bind_cb) {
			function.SetBindCallback(CV2WindowBind);
		}
		if (info.eval_cb) {
			function.SetEvaluateCallback(CV2WindowEval);
		}
		function.SetExtraFunctionInfo<CV2WindowFunctionInfo>(info);
		return function;
	}

	DatabaseInstance &db;
	Identifier name;
	FunctionSignature signature;
	WindowFunctionProperties properties;
	Identifier schema = Identifier::DefaultSchema();
	CV2FunctionDocs docs;
	CV2WindowFunctionInfo info;
};

} // namespace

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

DUCKDB_V2_ERROR duckdb_v2_window_function_set_bind_callback(duckdb_v2_window_function_handle function,
                                                            duckdb_v2_window_function_bind_callback_fn callback,
                                                            duckdb_v2_error_info_handle *err) {
	DUCKDB_CHECK_ARG(function);
	return WithErrorHandler(err, [&]() { Convert(function)->info.bind_cb = callback; });
}

DUCKDB_V2_ERROR duckdb_v2_window_function_set_evaluate_callback(duckdb_v2_window_function_handle function,
                                                                duckdb_v2_window_function_evaluate_callback_fn callback,
                                                                duckdb_v2_error_info_handle *err) {
	DUCKDB_CHECK_ARG(function);
	return WithErrorHandler(err, [&]() { Convert(function)->info.eval_cb = callback; });
}

DUCKDB_V2_ERROR duckdb_v2_window_function_set_bounds_callback(duckdb_v2_window_function_handle function,
                                                              duckdb_v2_window_function_bounds_callback_fn callback,
                                                              duckdb_v2_error_info_handle *err) {
	return DUCKDB_V2_ERROR_API; // Not yet implemented
}

DUCKDB_V2_ERROR duckdb_v2_window_function_set_user_data(duckdb_v2_window_function_handle function,
                                                        duckdb_v2_opaque *data, duckdb_v2_error_info_handle *err) {
	return DUCKDB_V2_ERROR_API; // Not yet implemented
}

DUCKDB_V2_ERROR duckdb_v2_window_function_evaluate_get_user_data(duckdb_v2_window_function_eval_info_handle info,
                                                                 void **data, duckdb_v2_error_info_handle *err) {
	DUCKDB_CHECK_ARG(info);
	DUCKDB_CHECK_ARG(data);
	return WithErrorHandler(err, [&]() { *data = Convert(info)->in_user_data; });
}

DUCKDB_V2_ERROR duckdb_v2_window_function_evaluate_get_bind_data(duckdb_v2_window_function_eval_info_handle info,
                                                                 void **data, duckdb_v2_error_info_handle *err) {
	DUCKDB_CHECK_ARG(info);
	DUCKDB_CHECK_ARG(data);
	return WithErrorHandler(err, [&]() { *data = Convert(info)->in_bind_data; });
}

DUCKDB_V2_ERROR duckdb_v2_window_function_evaluate_get_row_count(duckdb_v2_window_function_eval_info_handle info,
                                                                 idx_t *count, duckdb_v2_error_info_handle *err) {
	DUCKDB_CHECK_ARG(info);
	DUCKDB_CHECK_ARG(count);
	return WithErrorHandler(err, [&]() { *count = Convert(info)->bounds->size(); });
}

DUCKDB_V2_ERROR duckdb_v2_window_function_evaluate_get_row_index(duckdb_v2_window_function_eval_info_handle info,
                                                                 idx_t *index, duckdb_v2_error_info_handle *err) {
	DUCKDB_CHECK_ARG(info);
	DUCKDB_CHECK_ARG(index);
	return WithErrorHandler(err, [&]() { *index = Convert(info)->row_idx; });
}

DUCKDB_V2_ERROR duckdb_v2_window_function_evaluate_get_arg(duckdb_v2_window_function_eval_info_handle info, idx_t index,
                                                           duckdb_v2_vector_handle *vector,
                                                           duckdb_v2_error_info_handle *err) {
	DUCKDB_CHECK_ARG(info);
	DUCKDB_CHECK_ARG(vector);
	return WithErrorHandler(err, [&]() {
		auto &eval_info = *Convert(info);
		const auto &child_idx = *eval_info.child_idx;
		if (index >= child_idx.size()) {
			throw duckdb::InvalidInputException("Index out of bounds in duckdb_v2_window_function_evaluate_get_arg");
		}
		*vector = Convert(&eval_info.eval_chunk->data[child_idx[index]]);
	});
}

DUCKDB_V2_ERROR duckdb_v2_window_function_evaluate_get_result(duckdb_v2_window_function_eval_info_handle info,
                                                              duckdb_v2_vector_handle *vector,
                                                              duckdb_v2_error_info_handle *err) {
	DUCKDB_CHECK_ARG(info);
	DUCKDB_CHECK_ARG(vector);
	return WithErrorHandler(err, [&]() { *vector = Convert(Convert(info)->result); });
}
