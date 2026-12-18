#include <common/net/message/storage/quota/GetQuotaInfoRespMsg.h>
#include <program/Program.h>
#include <toolkit/QuotaTk.h>
#include "common/app/log/Logger.h"

#include "GetQuotaInfoMsgEx.h"
#include "common/storage/quota/Quota.h"
#include "common/storage/quota/QuotaData.h"

bool GetQuotaInfoMsgEx::processIncoming(ResponseContext& ctx) {
   const char* logContext = "GetQuotaInfo (GetQuotaInfoMsg incoming)";
   QuotaDataMap result;

   auto* const target = Program::getApp()->getStorageTargets()->getTarget(getTargetNumID());
   if(target == nullptr) {
      LOG_CTX(QUOTA, ERR, logContext, "Invalid target ID", ("targetID", getTargetNumID()));
      return false;
   }

   // The maximum entries that fit in the response message, taking the whole message into account
   const unsigned maxResults =
      (Program::getApp()->getConfig()->getTuneWorkerBufSize()
      - NETMSG_HEADER_LENGTH - GetQuotaInfoRespMsg::SERIALIZED_SIZE)
      / QuotaData::SERIALIZED_SIZE;

   const auto device = target->getQuotaBlockDevice();

   // Query according to the request. On failure, fail the complete request to
   // avoid reporting only a part of the ids.
   switch(getQueryType()) {
      case QUERY_TYPE_ALL_ID: {
         const auto res = QuotaTk::queryEntriesInRange(device, target->getID(), 0, UINT32_MAX, maxResults, getType(), result);

         if(res != FhgfsOpsErr_SUCCESS) {
            LOG_CTX(QUOTA, ERR, logContext, "Quota all enumeration failed", res, ("targetID", getTargetNumID()));
            return false;
         }
      } break;

      case QUERY_TYPE_ID_RANGE: {
         const auto res = QuotaTk::queryEntriesInRange(device, target->getID(),
            getIDRangeStart(), getIDRangeEnd(), maxResults, getType(), result);

         if(res != FhgfsOpsErr_SUCCESS) {
            LOG_CTX(QUOTA, ERR, logContext, "Quota range enumeration failed", res, ("targetID", getTargetNumID()), ("start", getIDRangeStart()), ("end", getIDRangeEnd()));
            return false;
         }
      } break;

      case QUERY_TYPE_ID_LIST: {
         auto res = QuotaTk::queryEntriesInList(device, target->getID(), getType(), getIDList(), result);

         if(res != FhgfsOpsErr_SUCCESS) {
            LOG_CTX(QUOTA, ERR, logContext, "Quota list enumeration failed", res, ("targetID", getTargetNumID()), ("listLength", getIDList().size()));
            return false;
         }
      } break;

      case QUERY_TYPE_SINGLE_ID: {
         UIntList ids;
         ids.push_back(getID());
         auto res = QuotaTk::queryEntriesInList(device, target->getID(), getType(), ids, result);

         if(res != FhgfsOpsErr_SUCCESS) {
            LOG_CTX(QUOTA, ERR, logContext, "Quota single request failed", res, ("targetID", getTargetNumID()), ("id", getID()));
            return false;
         }
      } break;

      default: {
         LOG_CTX(QUOTA, ERR, logContext, "Invalid quota query type", ("queryType", getQueryType()));
         return false;
      }
   }

   auto const quotaInodeSupport = target->getQuotaBlockDevice().quotaInodeSupportFromBlockDevice();

   GetQuotaInfoRespMsg resp(&result, quotaInodeSupport);
   // List mode doesn't support chunking, so we don't report more entries.
   bool hasMoreEntriesSupported = getQueryType() == QUERY_TYPE_ID_RANGE || getQueryType() == QUERY_TYPE_ALL_ID;
   if(hasMoreEntriesSupported && maxResults <= result.size()) {
      resp.addMsgHeaderCompatFeatureFlag(GetQuotaInfoRespMsg::HAS_MORE_ENTRIES_COMPATFLAG);
   }

   ctx.sendResponse(resp);

   return true;
}
