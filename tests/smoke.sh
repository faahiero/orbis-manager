#!/usr/bin/env bash
# Smoke tests for OrbisMgr-host
# Runs automated API tests and outputs JUnit XML for CI integration

set -euo pipefail

# Determine project root (directory containing this script's parent)
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(dirname "$SCRIPT_DIR")"

# Configuration
HOST="127.0.0.1"
PORT=7070
BASE_URL="http://${HOST}:${PORT}"
ORBIS_ROOT=""
UPLOAD_TMP_FILE=""
BINARY="${PROJECT_ROOT}/OrbisMgr-host"
JUNIT_FILE="${PROJECT_ROOT}/smoke-results.xml"

# Test tracking
TESTS_RUN=0
TESTS_PASSED=0
TESTS_FAILED=0
JUNIT_TESTCASES=""

# Colors for output
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m' # No Color

# Helper: log message
log() {
    echo -e "${GREEN}[SMOKE]${NC} $*"
}

log_warn() {
    echo -e "${YELLOW}[SMOKE]${NC} $*"
}

log_error() {
    echo -e "${RED}[SMOKE]${NC} $*"
}

# Helper: escape XML special characters
xml_escape() {
    python3 - "$1" <<'PY'
import sys
from xml.sax.saxutils import escape
print(escape(sys.argv[1], {'"': '&quot;', "'": '&apos;'}), end='')
PY
}

# Helper: add JUnit testcase
add_junit_testcase() {
    local name="$1"
    local status="$2"  # passed, failed
    local duration="$3"
    local message="${4:-}"
    local output="${5:-}"

    local esc_name
    esc_name="$(xml_escape "$name")"
    local failure_content=""
    if [[ "$status" == "failed" ]]; then
        local esc_msg esc_out
        esc_msg="$(xml_escape "$message")"
        esc_out="$(xml_escape "$output")"
        failure_content="<failure message=\"${esc_msg}\">${esc_out}</failure>"
    fi

    JUNIT_TESTCASES="${JUNIT_TESTCASES}
    <testcase name=\"${esc_name}\" classname=\"OrbisMgr.SmokeTests\" time=\"${duration}\">${failure_content}</testcase>"
}

# Helper: run a test with timing
run_test() {
    local name="$1"
    shift
    local start_time
    start_time=$(date +%s.%N)

    local output
    local exit_code=0
    output="$("$@" 2>&1)" || exit_code=$?

    local end_time
    end_time=$(date +%s.%N)
    local duration
    duration=$(awk "BEGIN {print ${end_time} - ${start_time}}")

    TESTS_RUN=$((TESTS_RUN + 1))

    if [[ $exit_code -eq 0 ]]; then
        TESTS_PASSED=$((TESTS_PASSED + 1))
        log "${GREEN}PASS${NC}: $name (${duration}s)"
        add_junit_testcase "$name" "passed" "$duration"
    else
        TESTS_FAILED=$((TESTS_FAILED + 1))
        log_error "${RED}FAIL${NC}: $name (${duration}s)"
        log_error "  Output: $output"
        add_junit_testcase "$name" "failed" "$duration" "Test failed" "$output"
    fi
}

# Helper: make HTTP request and check response
http_get() {
    local endpoint="$1"
    local expected_status="${2:-200}"
    local extra_args="${3:-}"

    local response
    response=$(curl -sS -w "\n%{http_code}" -H "Host: ${HOST}:${PORT}" $extra_args "${BASE_URL}${endpoint}" 2>&1) || return 1

    local http_code
    http_code=$(echo "$response" | tail -1)
    local body
    body=$(echo "$response" | head -n -1)

    if [[ "$http_code" != "$expected_status" ]]; then
        echo "Expected HTTP $expected_status, got $http_code"
        echo "Body: $body"
        return 1
    fi

    echo "$body"
    return 0
}

http_post() {
    local endpoint="$1"
    local data="$2"
    local expected_status="${3:-200}"
    local origin="${4:-http://${HOST}:${PORT}}"
    local referer="${5:-http://${HOST}:${PORT}/}"

    local response
    response=$(curl -sS -w "\n%{http_code}" \
        -H "Host: ${HOST}:${PORT}" \
        -H "Origin: ${origin}" \
        -H "Referer: ${referer}" \
        -H "Content-Type: application/x-www-form-urlencoded" \
        -X POST \
        --data "$data" \
        "${BASE_URL}${endpoint}" 2>&1) || return 1

    local http_code
    http_code=$(echo "$response" | tail -1)
    local body
    body=$(echo "$response" | head -n -1)

    if [[ "$http_code" != "$expected_status" ]]; then
        echo "Expected HTTP $expected_status, got $http_code"
        echo "Body: $body"
        return 1
    fi

    echo "$body"
    return 0
}

http_post_multipart() {
    local endpoint="$1"
    local file_path="$2"
    local form_field="${3:-file}"
    local path_param="${4:-/data/upload_test.txt}"
    local expected_status="${5:-200}"
    local origin="${6:-http://${HOST}:${PORT}}"
    local referer="${7:-http://${HOST}:${PORT}/}"

    local response
    response=$(curl -sS -w "\n%{http_code}" \
        -H "Host: ${HOST}:${PORT}" \
        -H "Origin: ${origin}" \
        -H "Referer: ${referer}" \
        -F "${form_field}=@${file_path}" \
        -F "path=${path_param}" \
        "${BASE_URL}${endpoint}" 2>&1) || return 1

    local http_code
    http_code=$(echo "$response" | tail -1)
    local body
    body=$(echo "$response" | head -n -1)

    if [[ "$http_code" != "$expected_status" ]]; then
        echo "Expected HTTP $expected_status, got $http_code"
        echo "Body: $body"
        return 1
    fi

    echo "$body"
    return 0
}

# Helper: check JSON has ok:true (for endpoints that return it)
check_json_ok() {
    local json="$1"
    python3 - "$json" <<'PY'
import json, sys
try:
    data = json.loads(sys.argv[1])
except Exception:
    sys.exit(1)
sys.exit(0 if isinstance(data, dict) and data.get("ok") is True else 1)
PY
}

# Helper: check JSON is valid object
check_json_valid() {
    local json="$1"
    python3 - "$json" <<'PY'
import json, sys
try:
    data = json.loads(sys.argv[1])
except Exception:
    sys.exit(1)
sys.exit(0 if isinstance(data, dict) else 1)
PY
}

# Test functions for GET endpoints
test_status_endpoint() {
    local body
    body=$(http_get "/api/status")
    # /api/status returns full status object without "ok":true
    check_json_valid "$body" && echo "$body" | grep -q '"console"'
}

test_library_endpoint() {
    local body
    body=$(http_get "/api/library")
    # /api/library returns full library object without "ok":true
    check_json_valid "$body" && echo "$body" | grep -q '"apps"'
}

test_pkg_list_endpoint() {
    local body
    body=$(http_get "/api/pkg/list")
    check_json_ok "$body"
}

test_plugins_endpoint() {
    local body
    body=$(http_get "/api/plugins")
    check_json_ok "$body"
}

test_klog_endpoint() {
    local body
    body=$(http_get "/api/klog")
    check_json_ok "$body"
}

test_fan_rules_endpoint() {
    local body
    body=$(http_get "/api/fan/rules")
    check_json_ok "$body"
}

test_fan_endpoint() {
    local body
    body=$(http_post "/api/fan" "mode=balanced&target=70" "200")
    check_json_ok "$body" || return 1

    local empty_body
    empty_body=$(http_post "/api/fan" "" "400")
    check_json_valid "$empty_body" || return 1

    local non_num_body
    non_num_body=$(http_post "/api/fan" "target=abc" "400")
    check_json_valid "$non_num_body" || return 1
}

test_fan_rules_post_and_verify() {
    local body
    body=$(http_post "/api/fan/rules" "title_id=CUSA00911&mode=cool" "200")
    check_json_ok "$body" || return 1

    local rules_body
    rules_body=$(http_get "/api/fan/rules")
    python3 - "$rules_body" <<'PY'
import json, sys
d = json.loads(sys.argv[1])
rules = d.get("rules", [])
if not d.get("ok") or not isinstance(rules, list):
    sys.exit(1)
found = any(
    isinstance(r, dict) and r.get("title_id") == "CUSA00911" and r.get("mode") == "cool"
    for r in rules
)
sys.exit(0 if found else 1)
PY
}

test_autosync_config_endpoint() {
    local body
    body=$(http_get "/api/autosync/config")
    check_json_valid "$body"
}

test_autosync_health_endpoint() {
    local body
    body=$(http_get "/api/autosync/health")
    check_json_valid "$body"
}

test_app_launch_invalid_title_id() {
    local body
    body=$(http_post "/api/app/launch" "title_id=INVALID" "400")
    check_json_valid "$body"
}

test_method_not_allowed_405() {
    http_get "/api/power" "405" >/dev/null || return 1
    http_get "/api/fan" "405" >/dev/null || return 1
    http_get "/api/notify" "405" >/dev/null || return 1
    http_post "/api/autosync/health" "" "405" >/dev/null || return 1
}

test_files_list_endpoint() {
    local body
    body=$(http_get "/api/files?path=/data")
    check_json_ok "$body"
}

# Test functions for POST endpoints
test_power_endpoint() {
    local body
    body=$(http_post "/api/power" "action=buzzer")
    check_json_ok "$body"
}

test_notify_endpoint() {
    local body
    body=$(http_post "/api/notify" "msg=Smoke%20test%20notification")
    check_json_ok "$body"
}

test_app_launch_endpoint() {
    local body
    body=$(http_post "/api/app/launch" "title_id=CUSA00001")
    # Just verify it returns valid JSON response with "ok" field
    check_json_valid "$body" && echo "$body" | grep -q '"ok"'
}

test_app_kill_endpoint() {
    local body
    body=$(http_post "/api/app/kill" "title_id=CUSA00001")
    check_json_valid "$body" && echo "$body" | grep -q '"ok"'
}

test_files_mkdir_endpoint() {
    local body
    body=$(http_post "/api/files/mkdir" "path=/data/smoke_test_dir")
    check_json_ok "$body"
}

test_files_delete_endpoint() {
    local body
    body=$(http_post "/api/files/delete" "path=/data/smoke_test_dir")
    check_json_ok "$body"
}

test_files_rename_endpoint() {
    # First create a test file
    mkdir -p "${ORBIS_ROOT}/data"
    echo "test content" > "${ORBIS_ROOT}/data/smoke_test_rename_from.txt"

    local body
    body=$(http_post "/api/files/rename" "from=/data/smoke_test_rename_from.txt&to=/data/smoke_test_rename_to.txt")
    check_json_ok "$body"
}

test_files_copy_endpoint() {
    # Create source file
    echo "copy test" > "${ORBIS_ROOT}/data/smoke_test_copy_src.txt"

    local body
    body=$(http_post "/api/files/copy" "from=/data/smoke_test_copy_src.txt&to=/data/smoke_test_copy_dst.txt")
    check_json_ok "$body"
}

test_files_save_endpoint() {
    local expected_content="Hello World Raw Smoke Test"
    local response
    response=$(curl -sS -w "\n%{http_code}" \
        -H "Host: ${HOST}:${PORT}" \
        -H "Origin: http://${HOST}:${PORT}" \
        -H "Referer: http://${HOST}:${PORT}/" \
        -H "Content-Type: text/plain" \
        -X POST \
        --data-binary "$expected_content" \
        "${BASE_URL}/api/files/save?path=/data/smoke_test_save.txt" 2>&1) || return 1

    local http_code
    http_code=$(echo "$response" | tail -1)
    local body
    body=$(echo "$response" | head -n -1)

    if [[ "$http_code" != "200" ]]; then
        echo "Expected HTTP 200, got $http_code"
        echo "Body: $body"
        return 1
    fi

    check_json_ok "$body" || return 1

    local saved_file="${ORBIS_ROOT}/data/smoke_test_save.txt"
    if [[ ! -f "$saved_file" ]]; then
        echo "Saved file missing on disk: $saved_file"
        return 1
    fi
    local actual_content
    actual_content="$(cat "$saved_file")"
    if [[ "$actual_content" != "$expected_content" ]]; then
        echo "Disk content mismatch: expected '$expected_content', got '$actual_content'"
        return 1
    fi
}

test_files_upload_endpoint() {
    # Create a test file to upload
    echo "upload test content" > "$UPLOAD_TMP_FILE"

    local response
    response=$(curl -sS -w "\n%{http_code}" \
        -H "Host: ${HOST}:${PORT}" \
        -H "Origin: http://${HOST}:${PORT}" \
        -H "Referer: http://${HOST}:${PORT}/" \
        -F "file=@${UPLOAD_TMP_FILE}" \
        "${BASE_URL}/api/files/upload?path=/data/smoke_upload_test.txt" 2>&1) || return 1

    local http_code
    http_code=$(echo "$response" | tail -1)
    local body
    body=$(echo "$response" | head -n -1)

    if [[ "$http_code" != "200" ]]; then
        echo "Expected HTTP 200, got $http_code"
        echo "Body: $body"
        return 1
    fi

    check_json_ok "$body"
}

# Security tests
test_path_traversal_blocked() {
    # Try to access /data/../../etc/passwd - should be blocked
    local response
    response=$(curl -sS -w "\n%{http_code}" \
        -H "Host: ${HOST}:${PORT}" \
        -H "Origin: http://${HOST}:${PORT}" \
        -H "Referer: http://${HOST}:${PORT}/" \
        "${BASE_URL}/api/files?path=/data/../../etc/passwd" 2>&1) || return 1

    local http_code
    http_code=$(echo "$response" | tail -1)

    # Should return 400 or 403, not 200
    if [[ "$http_code" == "200" ]]; then
        echo "Path traversal was NOT blocked! Got HTTP 200"
        return 1
    fi

    # Check it's a proper error response
    local body
    body=$(echo "$response" | head -n -1)
    echo "$body" | grep -q '"ok":false' || return 1
}

test_csrf_blocked_evil_origin() {
    # Try POST with evil origin - should be blocked (403)
    local response
    response=$(curl -sS -w "\n%{http_code}" \
        -H "Host: ${HOST}:${PORT}" \
        -H "Origin: http://evil.com" \
        -H "Referer: http://evil.com/" \
        -H "Content-Type: application/x-www-form-urlencoded" \
        -X POST \
        --data "action=buzzer" \
        "${BASE_URL}/api/power" 2>&1) || return 1

    local http_code
    http_code=$(echo "$response" | tail -1)

    if [[ "$http_code" != "403" ]]; then
        echo "CSRF with evil origin was NOT blocked! Got HTTP $http_code"
        return 1
    fi

    local body
    body=$(echo "$response" | head -n -1)
    echo "$body" | grep -q '"ok":false' || return 1
}

test_csrf_blocked_no_origin() {
    # Try POST without Origin/Referer - should be blocked (403)
    local response
    response=$(curl -sS -w "\n%{http_code}" \
        -H "Host: ${HOST}:${PORT}" \
        -H "Content-Type: application/x-www-form-urlencoded" \
        -X POST \
        --data "action=buzzer" \
        "${BASE_URL}/api/power" 2>&1) || return 1

    local http_code
    http_code=$(echo "$response" | tail -1)

    if [[ "$http_code" != "403" ]]; then
        echo "CSRF without origin was NOT blocked! Got HTTP $http_code"
        return 1
    fi

    local body
    body=$(echo "$response" | head -n -1)
    echo "$body" | grep -q '"ok":false' || return 1
}

# Streaming tests
test_streaming_download() {
    # Create a test file
    echo "streaming download test content" > "${ORBIS_ROOT}/data/smoke_download_test.txt"

    local response
    response=$(curl -sS -w "\n%{http_code}" \
        -H "Host: ${HOST}:${PORT}" \
        -H "Origin: http://${HOST}:${PORT}" \
        -H "Referer: http://${HOST}:${PORT}/" \
        "${BASE_URL}/api/files/download?path=/data/smoke_download_test.txt" 2>&1) || return 1

    local http_code
    http_code=$(echo "$response" | tail -1)

    if [[ "$http_code" != "200" ]]; then
        echo "Download streaming failed! Got HTTP $http_code"
        return 1
    fi

    local body
    body=$(echo "$response" | head -n -1)
    echo "$body" | grep -q "streaming download test content" || return 1
}

test_streaming_zip() {
    # Create test directory with files
    mkdir -p "${ORBIS_ROOT}/data/smoke_zip_dir"
    echo "file1" > "${ORBIS_ROOT}/data/smoke_zip_dir/file1.txt"
    echo "file2" > "${ORBIS_ROOT}/data/smoke_zip_dir/file2.txt"

    local response
    response=$(curl -sS -w "\n%{http_code}" \
        -H "Host: ${HOST}:${PORT}" \
        -H "Origin: http://${HOST}:${PORT}" \
        -H "Referer: http://${HOST}:${PORT}/" \
        "${BASE_URL}/api/files/zip?path=/data/smoke_zip_dir" 2>&1) || return 1

    local http_code
    http_code=$(echo "$response" | tail -1)

    if [[ "$http_code" != "200" ]]; then
        echo "ZIP streaming failed! Got HTTP $http_code"
        return 1
    fi

    local body
    body=$(echo "$response" | head -n -1)

    # Check it's a ZIP file (starts with PK header)
    if ! echo -n "$body" | head -c 2 | grep -q $'PK'; then
        echo "ZIP response doesn't have PK header"
        return 1
    fi
}

run_server_stops_cleanly_test() {
    local name="Server stops cleanly on /api/power exit"
    local start_time end_time duration output="" exit_code=0
    start_time=$(date +%s.%N)

    local body
    if ! body=$(http_post "/api/power" "action=exit" 2>&1); then
        output="$body"
        exit_code=1
    elif ! check_json_ok "$body"; then
        output="Invalid response: $body"
        exit_code=1
    else
        # Wait for process to exit in parent shell so wait() returns real exit status
        local max_wait=10
        local waited=0
        while kill -0 "$SERVER_PID" 2>/dev/null; do
            sleep 0.5
            waited=$((waited + 1))
            if [[ $waited -gt $max_wait ]]; then
                output="Server did not exit cleanly within $((max_wait / 2))s"
                exit_code=1
                break
            fi
        done

        if [[ $exit_code -eq 0 ]]; then
            local srv_rc=0
            wait "$SERVER_PID" || srv_rc=$?
            SERVER_PID=""
            if [[ $srv_rc -ne 0 ]]; then
                output="Server exited with code $srv_rc"
                exit_code=1
            fi
        fi
    fi

    end_time=$(date +%s.%N)
    duration=$(awk "BEGIN {print ${end_time} - ${start_time}}")
    TESTS_RUN=$((TESTS_RUN + 1))

    if [[ $exit_code -eq 0 ]]; then
        TESTS_PASSED=$((TESTS_PASSED + 1))
        log "${GREEN}PASS${NC}: $name (${duration}s)"
        add_junit_testcase "$name" "passed" "$duration"
    else
        TESTS_FAILED=$((TESTS_FAILED + 1))
        log_error "${RED}FAIL${NC}: $name (${duration}s)"
        log_error "  Output: $output"
        add_junit_testcase "$name" "failed" "$duration" "Test failed" "$output"
    fi
}

# Main execution
main() {
    ORBIS_ROOT="$(mktemp -d -t orbis-smoke-XXXXXX)"
    UPLOAD_TMP_FILE="$(mktemp -t orbis-smoke-upload-XXXXXX)"
    mkdir -p "$ORBIS_ROOT/data"

    log "Starting OrbisMgr-host smoke tests"
    log "ORBIS_ROOT: $ORBIS_ROOT"
    log "Binary: $BINARY"
    log "Base URL: $BASE_URL"

    # Build if binary doesn't exist
    if [[ ! -f "$BINARY" ]]; then
        log "Binary not found, building..."
        (cd "$PROJECT_ROOT" && make host)
    fi

    # Start server
    log "Starting OrbisMgr-host on port $PORT..."
    ORBIS_ROOT="$ORBIS_ROOT" "$BINARY" &
    SERVER_PID=$!

    # Wait for server to be ready
    log "Waiting for server to be ready on port $PORT..."
    local max_wait=30
    local waited=0
    while ! curl -sS -f -H "Host: ${HOST}:${PORT}" "${BASE_URL}/api/status" >/dev/null 2>&1; do
        sleep 0.5
        waited=$((waited + 1))
        if [[ $waited -gt $max_wait ]]; then
            log_error "Server failed to start within ${max_wait}s"
            kill "$SERVER_PID" 2>/dev/null || true
            exit 1
        fi
    done
    log "Server ready (PID: $SERVER_PID)"

    # Run GET endpoint tests
    log "=== Testing GET endpoints ==="
    run_test "GET /api/status" test_status_endpoint
    run_test "GET /api/library" test_library_endpoint
    run_test "GET /api/pkg/list" test_pkg_list_endpoint
    run_test "GET /api/plugins" test_plugins_endpoint
    run_test "GET /api/klog" test_klog_endpoint
    run_test "GET /api/fan/rules" test_fan_rules_endpoint
    run_test "GET /api/autosync/config" test_autosync_config_endpoint
    run_test "GET /api/autosync/health" test_autosync_health_endpoint
    run_test "GET /api/files?path=/data" test_files_list_endpoint

    # Run POST endpoint tests (with CSRF protection)
    log "=== Testing POST endpoints with CSRF ==="
    run_test "POST /api/power (buzzer)" test_power_endpoint
    run_test "POST /api/notify" test_notify_endpoint
    run_test "POST /api/fan (valid, empty 400, non-numeric 400)" test_fan_endpoint
    run_test "POST /api/fan/rules (save & verify)" test_fan_rules_post_and_verify
    run_test "POST /api/app/launch" test_app_launch_endpoint
    run_test "POST /api/app/launch (invalid title_id 400)" test_app_launch_invalid_title_id
    run_test "POST /api/app/kill" test_app_kill_endpoint
    run_test "POST /api/files/mkdir" test_files_mkdir_endpoint
    run_test "POST /api/files/delete" test_files_delete_endpoint
    run_test "POST /api/files/rename" test_files_rename_endpoint
    run_test "POST /api/files/copy" test_files_copy_endpoint
    run_test "POST /api/files/save" test_files_save_endpoint
    run_test "POST /api/files/upload" test_files_upload_endpoint

    # Security tests
    log "=== Testing security protections ==="
    run_test "Path traversal blocked (/data/../../etc/passwd)" test_path_traversal_blocked
    run_test "CSRF blocked (evil.com origin)" test_csrf_blocked_evil_origin
    run_test "CSRF blocked (no origin header)" test_csrf_blocked_no_origin
    run_test "HTTP 405 Method Not Allowed checks" test_method_not_allowed_405

    # Streaming tests
    log "=== Testing streaming endpoints ==="
    run_test "Streaming download /api/files/download" test_streaming_download
    run_test "Streaming zip /api/files/zip" test_streaming_zip

    # Test clean shutdown (must run in parent shell to wait on SERVER_PID)
    log "=== Testing clean shutdown ==="
    run_server_stops_cleanly_test

    # Cleanup
    rm -rf "$ORBIS_ROOT"
    rm -f "$UPLOAD_TMP_FILE"
    ORBIS_ROOT=""
    UPLOAD_TMP_FILE=""

    # Generate JUnit XML
    log "Generating JUnit XML report: $JUNIT_FILE"
    local total_time=0
    # Calculate total time from testcases
    total_time=$(echo "$JUNIT_TESTCASES" | grep -o 'time="[^"]*"' | sed 's/time="//;s/"//' | awk '{sum+=$1} END {print sum}')
    if [[ -z "$total_time" ]]; then
        total_time=0
    fi

    cat > "$JUNIT_FILE" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<testsuite name="OrbisMgr Smoke Tests" tests="$TESTS_RUN" failures="$TESTS_FAILED" errors="0" skipped="0" time="$total_time" timestamp="$(date -u +"%Y-%m-%dT%H:%M:%S")">
$JUNIT_TESTCASES
</testsuite>
EOF

    # Summary
    log "=== Smoke Test Summary ==="
    log "Tests run:    $TESTS_RUN"
    log "Tests passed: $TESTS_PASSED"
    log "Tests failed: $TESTS_FAILED"

    if [[ $TESTS_FAILED -gt 0 ]]; then
        log_error "Some tests failed!"
        exit 1
    else
        log "All tests passed!"
        exit 0
    fi
}

# Trap cleanup on exit
cleanup() {
    if [[ -n "${SERVER_PID:-}" ]] && kill -0 "$SERVER_PID" 2>/dev/null; then
        log "Cleaning up server process..."
        kill "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
    fi
    if [[ -n "${ORBIS_ROOT:-}" && -d "$ORBIS_ROOT" ]]; then
        rm -rf "$ORBIS_ROOT"
    fi
    if [[ -n "${UPLOAD_TMP_FILE:-}" && -f "$UPLOAD_TMP_FILE" ]]; then
        rm -f "$UPLOAD_TMP_FILE"
    fi
}
trap cleanup EXIT INT TERM

# Run main
main "$@"