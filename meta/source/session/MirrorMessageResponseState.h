#pragma once

#include <common/net/message/control/GenericResponseMsg.h>
#include <common/storage/EntryInfo.h>
#include <common/storage/CacheObjectMetadata.h>
#include <common/storage/StatData.h>

#include <optional>

class MirroredMessageResponseState
{
   public:
      virtual ~MirroredMessageResponseState()
      {
      }

      virtual void sendResponse(NetMessage::ResponseContext& ctx) = 0;

      virtual bool changesObservableState() const = 0;

      void serialize(Serializer& ser) const;

      static std::unique_ptr<MirroredMessageResponseState> deserialize(Deserializer& des);

   protected:
      virtual uint32_t serializerTag() const = 0;
      virtual void serializeContents(Serializer& ser) const = 0;
};

template<typename RespMsgT, uint32_t SerializerTag>
class ErrorCodeResponseState : public MirroredMessageResponseState
{
   public:
      explicit ErrorCodeResponseState(Deserializer& des)
      {
         des % serdes::as<int32_t>(result);
      }

      explicit ErrorCodeResponseState(FhgfsOpsErr result) : result(result) {}

      void sendResponse(NetMessage::ResponseContext& ctx) override
      {
         if (result == FhgfsOpsErr_COMMUNICATION)
            ctx.sendResponse(
                  GenericResponseMsg(
                     GenericRespMsgCode_INDIRECTCOMMERR,
                     "Communication with storage targets failed"));
         else
            ctx.sendResponse(RespMsgT(result));
      }

      bool changesObservableState() const override
      {
         return result == FhgfsOpsErr_SUCCESS;
      }

      FhgfsOpsErr getResult() const { return result; }

   protected:
      uint32_t serializerTag() const override { return SerializerTag; }

      void serializeContents(Serializer& ser) const override
      {
         ser % serdes::as<int32_t>(result);
      }

   private:
      FhgfsOpsErr result;
};

// ErrorCodeResponseState plus the entry's post-op stat data and cache metadata for a caching client
// (RespMsgT needs addPostOpStat()). They are not serialized, so the mirrored state is unchanged and a
// state rebuilt from bytes sends just the result.
template<typename RespMsgT, uint32_t SerializerTag>
class PostOpResponseState : public ErrorCodeResponseState<RespMsgT, SerializerTag>
{
   typedef ErrorCodeResponseState<RespMsgT, SerializerTag> BaseType;

   public:
      using BaseType::BaseType;

      void sendResponse(NetMessage::ResponseContext& ctx) override
      {
         if (!postOpStat)
         {
            BaseType::sendResponse(ctx);
            return;
         }

         RespMsgT resp(this->getResult());
         resp.addPostOpStat(cacheMeta, *postOpStat);
         ctx.sendResponse(resp);
      }

      void setPostOpStat(const CacheObjectMetadata& cacheMeta, const StatData& statData)
      {
         this->cacheMeta = cacheMeta;
         this->postOpStat = statData;
      }

   protected:
      CacheObjectMetadata cacheMeta;
      std::optional<StatData> postOpStat;
};

template<typename RespMsgT, uint32_t SerializerTag>
class ErrorAndEntryResponseState : public MirroredMessageResponseState
{
   public:
      explicit ErrorAndEntryResponseState(Deserializer& des)
      {
         des
            % serdes::as<int32_t>(result)
            % info;
      }

      ErrorAndEntryResponseState(FhgfsOpsErr result, EntryInfo info)
         : result(result), info(std::move(info))
      {
      }

      void sendResponse(NetMessage::ResponseContext& ctx) override
      {
         if (result == FhgfsOpsErr_COMMUNICATION)
            ctx.sendResponse(
                  GenericResponseMsg(
                     GenericRespMsgCode_INDIRECTCOMMERR,
                     "Communication with storage targets failed"));
         else
            ctx.sendResponse(RespMsgT(result, &info));
      }

      bool changesObservableState() const override
      {
         return result == FhgfsOpsErr_SUCCESS;
      }

      FhgfsOpsErr getResult() const { return result; }

   protected:
      uint32_t serializerTag() const override { return SerializerTag; }

      void serializeContents(Serializer& ser) const override
      {
         ser
            % serdes::as<int32_t>(result)
            % info;
      }

   private:
      FhgfsOpsErr result;

   protected:
      EntryInfo info;
};

// ErrorAndEntryResponseState plus the post-op stat data and cache metadata, see PostOpResponseState.
template<typename RespMsgT, uint32_t SerializerTag>
class PostOpAndEntryResponseState : public ErrorAndEntryResponseState<RespMsgT, SerializerTag>
{
   typedef ErrorAndEntryResponseState<RespMsgT, SerializerTag> BaseType;

   public:
      using BaseType::BaseType;

      void sendResponse(NetMessage::ResponseContext& ctx) override
      {
         if (!postOpStat)
         {
            BaseType::sendResponse(ctx);
            return;
         }

         RespMsgT resp(this->getResult(), &this->info);
         resp.addPostOpStat(cacheMeta, *postOpStat);
         ctx.sendResponse(resp);
      }

      void setPostOpStat(const CacheObjectMetadata& cacheMeta, const StatData& statData)
      {
         this->cacheMeta = cacheMeta;
         this->postOpStat = statData;
      }

   private:
      CacheObjectMetadata cacheMeta;
      std::optional<StatData> postOpStat;
};

