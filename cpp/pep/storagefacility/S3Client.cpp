#include <pep/storagefacility/S3Client.hpp>
#include <pep/networking/HttpClient.hpp>
#include <pep/utils/Log.hpp>
#include <pep/messaging/MessageSequence.hpp>
#include <pep/networking/EndPoint.hpp>
#include <pep/networking/HTTPMessage.hpp> // for HTTPRequest, HTTPResponse
#include <pep/networking/HttpMethod.hpp>
#include <pep/storagefacility/S3.hpp> // for s3::request::Sign
#include <pep/storagefacility/S3Credentials.hpp> // for s3::Credentials
#include <pep/utils/Compare.hpp>
#include <pep/utils/Shared.hpp>

#include <sstream>
#include <algorithm>
#include <cassert>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/xml_parser.hpp>

#include <rxcpp/operators/rx-concat.hpp>
#include <rxcpp/operators/rx-map.hpp>
#include <rxcpp/rx-lite.hpp>

using namespace pep;
using namespace pep::s3;

namespace
{

const std::string LogTag ("S3Client");

// Client::Create returns an instance of the following class.
class ClientImp
  : public  Client,
    public  std::enable_shared_from_this<ClientImp>
{
public:
  ClientImp(const Client::Parameters& params);

  void start() override { http_->start(); }
  void shutdown() override { http_->shutdown(); }

private:
  std::shared_ptr<networking::HttpClient> http_;
  EndPoint endpoint_;

  rxcpp::observable<std::string> putObject(
      const std::string& name,
      const std::string& bucket,
      std::vector<std::shared_ptr<std::string>> payload) override;

  rxcpp::observable<std::shared_ptr<std::string>> getObject(
      const std::string& name,
      const std::string& bucket) override;

  // helper function to create a basic unsigned S3 http request
  HTTPRequest requestTemplate(
      const std::string& path,
      const networking::HttpMethod& method,
      std::vector<std::shared_ptr<std::string>> bodyparts={});

  // Throws an exception if the reponse doesn't have one of the accepted status codes (and logs about unexpected HTTP headers)
  void precheckResponse(const HTTPResponse& resp,
    const std::vector<unsigned int>& acceptedStatusCodes);

  std::set<std::string> unexpectedHeaders_;
};

// to define the contructor of ClientImp,
// we need the following function to pass
// Client::Parameters values to HttpClient::Create
std::shared_ptr<networking::HttpClient> CreateHttpClient(const Client::Parameters& params) {
  bool useHttps = params.useHttps.value_or(true);

  if (useHttps && params.caCertPath.has_value()) {
    PEP_LOG(LogTag, Severity::Info) << "Using \"" << params.caCertPath->string()
      << "\" to verify TLS certificate of " << params.endpoint.hostname
      << ":" << params.endpoint.port;
  }

  networking::HttpClient::Parameters httpParameters(*params.ioContext, useHttps, params.endpoint);
  httpParameters.caCertFilepath(params.caCertPath);

  // Sign requests right before they're sent instead of when they're created: requests may wait in the
  // HttpClient's queue, or be resent after an error, and S3 rejects requests whose X-Amz-Date is too old.
  httpParameters.onPrepareRequest([credentials = params.credentials](HTTPRequest& request) {
    pep::s3::request::Sign(request, credentials);
  });

  return networking::HttpClient::Create(std::move(httpParameters));
}

ClientImp::ClientImp(const Client::Parameters& params)
  : Client(),
    http_(CreateHttpClient(params)),
    endpoint_(params.endpoint)
{
  // nothing to do
}


HTTPRequest ClientImp::requestTemplate(
    const std::string& path,
    const networking::HttpMethod& method,
    std::vector<std::shared_ptr<std::string>> bodyparts)
{
  auto result = http_->makeRequest(method, path);
  assert(result.getBodyparts().empty());
  result.getBodyparts() = std::move(bodyparts);
  result.completeHeaders();
  return result;
}

void ClientImp::precheckResponse(const HTTPResponse& resp,
    const std::vector<unsigned int>& acceptedStatusCodes)
{
#ifndef SIMULATE_S3_BACKEND_FAILURE
  if (std::ranges::count(acceptedStatusCodes, resp.getStatusCode()) == 0)
#else
#ifdef __GNUC__
# pragma GCC diagnostic warning "-Wunreachable-code"
#endif
#endif
  {
#ifndef SIMULATE_S3_BACKEND_FAILURE
    PEP_LOG(LogTag, Severity::Warning) << "HTTP Request to S3 backend gave unexpected "
      << "status line: " << resp.getStatusCode() << " "
      << resp.getStatusMessage()
      << "; " << resp.getBody(); // TODO: remove (as it might leak info)
#else
    PEP_LOG(LogTag, Severity::Warning) << "Feigning failure of HTTP request"
      << " to S3 backend, because SIMULATE_S3_BACKEND_FAILURE was set.";
#endif
    throw std::runtime_error("Request to S3 backend failed.");
  }

  for (const auto& [key, value] : resp.getHeaders()) {

    // HTTP headers are case insensitive according to RFC2616
    static const std::set<std::string, CaseInsensitiveCompare> expected_headers = {
        "Accept-Ranges",  // we do not use this feature
        "Content-Length", // already used by the HttpClient class
        "Transfer-Encoding", // already used by the HttpClient class

        // We do not (yet) use this information, but acknowledge
        // it might be handed to us:
        "X-Amz-Bucket-Region", "Server", "Date",
        "X-Amz-Request-Id", // used for customer service
        "x-amz-storage-class", // Amazon hands us our storage class, for now we use use the STANDARD class, https://docs.aws.amazon.com/AmazonS3/latest/userguide/storage-class-intro.html
        "Content-Type",
        "Last-Modified",
        "x-amz-version-id", // see https://gitlab.pep.cs.ru.nl/pep/core/-/issues/2505
        "x-amz-checksum-crc32c", // see https://gitlab.pep.cs.ru.nl/pep/core/-/issues/2358
        // Add "x-amz-checksum-xyz" headers for other algorithms as needed: see https://docs.aws.amazon.com/AmazonS3/latest/userguide/checking-object-integrity.html

        // We're not a browser:
        "Content-Security-Policy", "X-Xss-Protection", "Vary",

        // We do use this one:
        "ETag",

        // We ignore "Connection: close", since we'll reconnect automatically.
        "Connection",

        // We don't use these from Google Cloud Storage:
        "Alt-Svc",
        "X-GUploader-UploadID",
        "x-amz-meta-goog-reserved-file-mtime",
        "x-amz-meta-x-goog-reserved-source-generation",
        "x-goog-generation",
        "x-goog-hash", // we get this via the ETag
        "x-goog-metageneration",
        "x-goog-stored-content-encoding",
        "x-goog-stored-content-length", // We use "Content-Length"
        "x-goog-storage-class",
        "Cache-Control",
        "Expires",

        // We don't use these from the ILS S3 storage:
        "age",
        "feed-0-status",
        "feed-0-statustime",
        "gateway-backend-id",
        "gateway-backend-timestamp",
        "gateway-protocol",
        "minreps",
        "policy-ecencoding-evaluated",
        "policy-ecencoding-evaluated-constrained",
        "policy-ecminstreamsize-evaluated",
        "policy-ecminstreamsize-evaluated-constrained",
        "policy-lifecycle-evaluated",
        "policy-lifecycle-evaluated-constrained",
        "policy-replicas-evaluated",
        "policy-replicas-evaluated-constrained",
        "policy-versioning-evaluated",
        "policy-versioning-evaluated-constrained",
        "via",
        "volume-hint",
        "x-amz-meta-mtime",
    };

    if (!expected_headers.contains(key)) {
      if (unexpectedHeaders_.emplace(key).second) {
        PEP_LOG(LogTag, Severity::Warning) << "Unexpected header '" << key << "' in response from S3 (with value '" << value << "')";
      }
    }
  }
}

rxcpp::observable<std::string> ClientImp::putObject(
      const std::string& name,
      const std::string& bucket,
      std::vector<std::shared_ptr<std::string>> payload)
{
  auto request = this->requestTemplate(
      "/" + bucket + "/" + name, // path
      networking::HttpMethod::Put, payload);

  return http_->sendRequest(std::move(request)).map(

  [self = SharedFrom(*this), name](HTTPResponse resp) -> std::string {

    self->precheckResponse(resp, { /* acceptable status code: */ 200 });

    if (!resp.hasHeader("ETag")) {
      throw std::runtime_error("S3 did not return the MD5 hash "
          "of the uploaded object (the 'ETag' header.)");
    }

    return resp.header("ETag");
  });

}

messaging::MessageSequence
  ClientImp::getObject(
      const std::string& name,
      const std::string& bucket)
{
  auto request = this->requestTemplate(
      "/" + bucket + "/" + name,
      networking::HttpMethod::Get);

  return http_->sendRequest(std::move(request)).map(

  [self = SharedFrom(*this), bucket, name](HTTPResponse resp)
    -> messaging::MessageSequence {

    self->precheckResponse(resp, { // acceptable status codes:
        200, // everything OK
        404  // it's OK if the key wasn't found
    });

    unsigned int status_code = resp.getStatusCode();

    if (status_code == 200)
      return rxcpp::observable<>::just(resp.getBodypart());

    assert(status_code == 404);

    // We must make sure we got a 404 because the key wasn't found
    // before we return no results.  If the 404 indicates for example
    // that the bucket wasn't found we want to throw an error.
    //
    // To this end we check that the error "Code" is "NoSuchKey".

    boost::property_tree::ptree errinf;

    {
      std::istringstream bodyss(resp.getBody());
      boost::property_tree::read_xml(bodyss, errinf);
    }

    std::string error_code = errinf.get<std::string>("Error.Code","");

    if (error_code == "") {
      throw std::runtime_error("S3 backend gave malformed error message: "
          + resp.getBody());
    }

    if (error_code != "NoSuchKey") {
      PEP_LOG(LogTag, Severity::Warning) << "GetObject request to S3 backend gave unexpected '"
        << error_code << "' error code, requesting '" << name << "' from bucket '"
        << bucket << "'";
      PEP_LOG(LogTag, Severity::Warning) << resp.getBody();

      throw std::runtime_error("Request to S3 backend failed");
    }

    return rxcpp::observable<>::empty<std::shared_ptr<std::string>>();

  }).concat();

}

}

std::shared_ptr<Client> Client::Create(const Client::Parameters& p) {
  return std::make_shared<ClientImp>(p);
}
