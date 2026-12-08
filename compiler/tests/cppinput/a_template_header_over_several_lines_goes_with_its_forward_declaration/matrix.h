#pragma once

template<typename T,
         int NumCol,
         int NumRow>
struct MatView;

template<typename T,
         int NumCol,
         int NumRow> struct MutableMatView;

template<typename T,
         /* The number of columns. */
         int NumCol = 2,
         int Alignment = ((NumCol > 2) ? 16 : 8)>
struct MatBase {
  T values[NumCol];
};

template<typename T, int NumCol, int NumRow>
struct MatView {
  const MatBase<T, NumCol> *base;
};

template<typename T, int NumCol, int NumRow>
struct MutableMatView {
  MatBase<T, NumCol> *base;
};
