// TemplateHead.inl: where the head of a template starts, its requires clause with it.
// Part of convert.cpp.

// The `template` of the head `template <...> requires ...` that ends right before token end, UINT32_MAX when none does:
// its clause's constraints are read forward as the grammar has them ([temp.pre] 1: primaries joined by `&&` and `||`), so
// one that ends in a concept's `>` (Unreal's UE_REQUIRES written out: `> requires (!!(...)) && BoolIdentityConcept<true>`)
// is a clause, not a header of its own. A head without a clause is none here (FileConverter::templateHeaderLineBefore).
static uint32_t constrainedTemplateHead(const std::vector<Token>& toks, uint32_t end)
{
  auto skip = [&](uint32_t k, P open, P close) -> uint32_t // past the bracket that closes the one at k
  {
    for (int depth = 0; k < end; ++k)
      if (toks[k].is(open))
        ++depth;
      else if (toks[k].is(close) && --depth == 0)
        return k + 1;
    return UINT32_MAX;
  };
  auto skipAngles = [&](uint32_t k) -> uint32_t // past the `>` that closes the `<` at k
  {
    for (int depth = 0; k < end; ++k)
    {
      if (toks[k].is(P::LParen) || toks[k].is(P::LBrace) || toks[k].is(P::LBracket))
      {
        k = toks[k].is(P::LParen) ? skip(k, P::LParen, P::RParen) : toks[k].is(P::LBrace) ? skip(k, P::LBrace, P::RBrace) : skip(k, P::LBracket, P::RBracket);
        if (k == UINT32_MAX)
          return UINT32_MAX;
        --k;
        continue;
      }
      depth += toks[k].is(P::Less) ? 1 : toks[k].is(P::Greater) ? -1 : toks[k].is(P::Shr) ? -2 : 0;
      if (depth <= 0)
        return depth == 0 ? k + 1 : UINT32_MAX;
    }
    return UINT32_MAX;
  };
  auto endsHead = [&](uint32_t k) // whether `<...> requires CONSTRAINTS` from k ends at end
  {
    k = toks[k].is(P::Less) ? skipAngles(k) : UINT32_MAX;
    if (k == UINT32_MAX || k >= end || !toks[k].is(Kw::requires_))
      return false;
    for (++k; k < end; ++k) // (past the `&&` or `||`)
    {
      if (toks[k].is(P::LParen))
        k = skip(k, P::LParen, P::RParen);
      else if (toks[k].is(Kw::requires_))
      {
        ++k;
        if (k < end && toks[k].is(P::LParen))
          k = skip(k, P::LParen, P::RParen);
        k = k < end && toks[k].is(P::LBrace) ? skip(k, P::LBrace, P::RBrace) : UINT32_MAX;
      }
      else
        for (bool name = false;;)
        {
          if (k < end && !name && (toks[k].getKind() == TokenKind::Identifier || toks[k].is(Kw::true_) || toks[k].is(Kw::false_)))
          {
            name = true;
            ++k;
          }
          else if (k < end && name && toks[k].is(P::Less))
          {
            k = skipAngles(k);
            if (k == UINT32_MAX)
              return false;
          }
          else if (k < end && toks[k].is(P::ColonColon))
          {
            name = false;
            ++k;
          }
          else if (name)
            break;
          else
            return false;
        }
      if (k == UINT32_MAX || k > end)
        return false;
      if (k == end)
        return true;
      if (!toks[k].is(P::AndAnd) && !toks[k].is(P::OrOr))
        return false;
    }
    return false;
  };
  int depth = 0;
  for (uint32_t k = end; k-- > 0;)
  {
    if (toks[k].is(P::RParen) || toks[k].is(P::RBrace) || toks[k].is(P::RBracket))
      ++depth;
    else if (toks[k].is(P::LParen) || toks[k].is(P::LBrace) || toks[k].is(P::LBracket))
    {
      if (depth-- == 0)
        return UINT32_MAX;
    }
    else if (depth == 0 && toks[k].is(P::Semi))
      return UINT32_MAX;
    // (a template template parameter's `template <...>` in the head ends elsewhere)
    else if (depth == 0 && toks[k].is(Kw::template_) && k + 1 < end && endsHead(k + 1))
      return k;
  }
  return UINT32_MAX;
}
