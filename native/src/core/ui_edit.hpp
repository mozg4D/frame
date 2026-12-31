#pragma once
#include "core/types.hpp"

#include <algorithm>
#include <deque>
#include <string>
#include <string_view>

namespace frame::ui {

// A focused editor uses byte ranges on boundaries between UTF-8 characters.
// Its local history is discarded when the scene receives the single edit.
class EditHistory {
    struct Patch {
        size_t at, anchor, caret;
        std::string removed, inserted;
        size_t charge() const {return sizeof(*this)+removed.capacity()+inserted.capacity();}
    };
    std::deque<Patch> edits_;
    size_t cursor_=0, charged_=0;
public:
    void clear() {edits_.clear();cursor_=charged_=0;}
    bool change(std::string& s,size_t& anchor,size_t& caret,size_t a,size_t b,std::string_view replacement) {
        if (a>b || b>s.size()) return false;
        if (s.compare(a,b-a,replacement)==0) {anchor=caret=a+replacement.size();return false;}
        while (cursor_<edits_.size()) {
            charged_-=edits_.back().charge();
            edits_.pop_back();
        }
        auto& p=edits_.emplace_back(Patch{a,anchor,caret,s.substr(a,b-a),std::string(replacement)});
        s.replace(a,b-a,p.inserted);
        anchor=caret=a+p.inserted.size();
        ++cursor_;charged_+=p.charge();
        while (charged_>8u*1024*1024 && cursor_>1) {
            charged_-=edits_.front().charge();
            edits_.pop_front(); --cursor_;
        }
        return true;
    }
    bool replay(std::string& s,size_t& anchor,size_t& caret,bool redo) {
        if (redo?cursor_==edits_.size():cursor_==0) return false;
        const auto& p=edits_[redo?cursor_:cursor_-1];
        const auto& from=redo?p.removed:p.inserted;
        if (p.at>s.size() || s.compare(p.at,from.size(),from)!=0) {clear();return false;}
        s.replace(p.at,from.size(),redo?p.inserted:p.removed);
        if (redo) {anchor=caret=p.at+p.inserted.size();++cursor_;}
        else {anchor=p.anchor;caret=p.caret;--cursor_;}
        return true;
    }
};

} // namespace frame::ui
