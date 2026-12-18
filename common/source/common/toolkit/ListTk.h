#pragma once

#include <common/Common.h>

#include <iterator>

class ListTk
{
   public:


   private:
      ListTk() {}


   public:
      // inliners

      template<typename T>
      static bool listsEqual(std::list<T>* listA, std::list<T>* listB)
      {
         // check sizes
         if ( listA->size() != listB->size() )
            return false;

         // sort both lists and compare elements
         listA->sort();
         listB->sort();

         typename std::list<T>::iterator iterA = listA->begin();
         typename std::list<T>::iterator iterB = listB->begin();

         while ( iterA != listA->end() )
         {
            T objectA = *iterA;
            T objectB = *iterB;

            if ( objectA != objectB )
               return false;

            iterA++;
            iterB++;
         }

         return true;
      }

      /* This function is meant to replace advance (http://www.cplusplus.com/reference/std/iterator
       * /advance/) from the STL in many cases. The problem with std::advance is, that if your list
       * contains x elements, you can still call advance(iter, x+y) without any problem. After
       * advancing to the lists end, it will just start at the beginning again.
       * This version of advance will stop at the end of the list and just set iter to list::end
       *
       * @param list the list used to check if the end is reached (should be the list, from which
       * iter was created)
       * @param iter the list's iterator
       * @param count how many elements to proceed
       * @return the actual element count, that was advanced
       */
      template<typename T, typename InputIterator>
      static unsigned advance(std::list<T>& list, InputIterator& iter, unsigned count)
      {
         for (unsigned i=0; i<count; i++)
         {
            if (iter == list.end())
               return i;

            iter++;
         }

         return count;
      }
};


