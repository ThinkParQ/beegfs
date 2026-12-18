#ifndef CURSOR_H_
#define CURSOR_H_


template<typename Obj>
class Cursor
{
   public:
      typedef Obj ElementType;

   private:
      class SourceBase
      {
         public:
            virtual ~SourceBase() {}

            virtual bool step() = 0;
            virtual ElementType* get() = 0;
      };

      template<typename Inner>
      class Source : public SourceBase
      {
         public:
            Source(Inner inner)
               : inner(inner)
            {
            }

            bool step()
            {
               return inner.step();
            }

            ElementType* get()
            {
               return inner.get();
            }

         private:
            Inner inner;
      };

   public:
      template<typename Inner>
      explicit Cursor(Inner inner)
         : source(std::make_shared<Source<Inner> >(inner) )
      {
      }

      bool step()
      {
         return source->step();
      }

      ElementType* get()
      {
         return source->get();
      }

   private:
      std::shared_ptr<SourceBase> source;
};

#endif
